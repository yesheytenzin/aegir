#include "codegen/emit_c.h"
#include "codegen/bc_analysis.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"
#include "ir/builtins.h"
#include "ir/builtins.h"
#include "ir/layout.h"
#include "runtime/rt.h"
#include "sema/sema.h"

typedef struct Buf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} Buf;

static void buf_init(Buf *b) {
    memset(b, 0, sizeof(*b));
}

static void buf_free(Buf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static void buf_reserve(Buf *b, size_t extra) {
    size_t need;
    size_t new_cap;
    char *tmp;
    if (b->failed) {
        return;
    }
    if (util_add_overflow(b->len, extra, &need) ||
        util_add_overflow(need, 1u, &need)) {
        b->failed = true;
        return;
    }
    if (need <= b->cap) {
        return;
    }
    new_cap = b->cap == 0 ? 4096u : b->cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = need;
            break;
        }
        new_cap *= 2u;
    }
    tmp = (char *)realloc(b->data, new_cap);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = new_cap;
}

static void buf_bytes(Buf *b, const void *data, size_t len) {
    if (len == 0 || b->failed) {
        return;
    }
    buf_reserve(b, len);
    if (b->failed) {
        return;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

static void buf_str(Buf *b, const char *s) {
    buf_bytes(b, s, strlen(s));
}

static void buf_c_path(Buf *b, const char *path) {
    size_t i;
    const char *p = path != NULL ? path : "<unknown>";
    buf_str(b, "\"");
    for (i = 0; p[i] != '\0'; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '\\' || c == '"') {
            buf_str(b, "\\");
            buf_bytes(b, &c, 1);
        } else if (c < 0x20u || c == 0x7Fu) {
            buf_str(b, "?");
        } else {
            buf_bytes(b, &c, 1);
        }
    }
    buf_str(b, "\"");
}

static void buf_fmt(Buf *b, const char *fmt, ...) AEGIR_PRINTF_FMT(2, 3);
static void buf_fmt(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_list copy;
    int n;
    if (b->failed) {
        return;
    }
    va_start(ap, fmt);
    va_copy(copy, ap);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(copy);
        b->failed = true;
        return;
    }
    buf_reserve(b, (size_t)n);
    if (!b->failed) {
        (void)vsnprintf(b->data + b->len, (size_t)n + 1u, fmt, copy);
        b->len += (size_t)n;
    }
    va_end(copy);
}

/* ------------------------------------------------------------------ */
/* Type names and layout                                               */
/* ------------------------------------------------------------------ */

static void emit_base_type(Buf *b, const BcModule *mod, TypeId id) {
    TypeKind k;
    if ((size_t)id >= (size_t)mod->ntypes) {
        buf_str(b, "void");
        return;
    }
    k = (TypeKind)mod->types[id].kind;
    switch (k) {
    case TY_VOID: buf_str(b, "void"); break;
    case TY_BOOL: buf_str(b, "bool"); break;
    case TY_I32: buf_str(b, "int32_t"); break;
    case TY_I64: buf_str(b, "int64_t"); break;
    case TY_U32: buf_str(b, "uint32_t"); break;
    case TY_U64: buf_str(b, "uint64_t"); break;
    case TY_F32: buf_str(b, "float"); break;
    case TY_F64: buf_str(b, "double"); break;
    case TY_STR: buf_str(b, "ag_str"); break;
    case TY_CHAN: buf_str(b, "RtChan *"); break;
    case TY_MUTEX: buf_str(b, "RtMutex *"); break;
    case TY_ATOMIC: buf_str(b, "RtAtomic *"); break;
    case TY_THREAD: buf_str(b, "RtThread *"); break;
    case TY_BUF: buf_str(b, "RtBuf *"); break;
    case TY_STRUCT:
    case TY_ENUM:
    case TY_ARRAY:
        buf_fmt(b, "ag_ty_%u", (unsigned)id);
        break;
    case TY_REF_SHARED:
    case TY_REF_MUT:
    case TY_PTR:
    case TY_PTR_MUT:
        buf_str(b, "void *");
        break;
    case TY_FN_PTR:
        buf_str(b, "ag_generic_fn");
        break;
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
        buf_str(b, "ag_slice");
        break;
    case TY_CTOR:
        buf_str(b, "void");
        break;
    case TY_FN:
        buf_str(b, "ag_fn");
        break;
    }
}

static void emit_value_type(Buf *b, const BcModule *mod, TypeId id) {
    if ((size_t)id < (size_t)mod->ntypes &&
        (mod->types[id].kind == (uint32_t)TY_REF_SHARED ||
         mod->types[id].kind == (uint32_t)TY_REF_MUT)) {
        buf_str(b, "void *");
        return;
    }
    emit_base_type(b, mod, id);
}

static const char *slot_wrapper_name(const BcModule *mod, TypeId st) {
    TypeKind k;
    if ((size_t)st >= (size_t)mod->ntypes) {
        return NULL;
    }
    k = (TypeKind)mod->types[st].kind;
    switch (k) {
    case TY_BOOL: return "ag_slot_bool";
    case TY_I32: return "ag_slot_i32";
    case TY_I64: return "ag_slot_i64";
    case TY_U32: return "ag_slot_u32";
    case TY_U64: return "ag_slot_u64";
    case TY_F32: return "ag_slot_f32";
    case TY_F64: return "ag_slot_f64";
    case TY_STR: return "ag_slot_str";
    default: return NULL;
    }
}

static void emit_param_type(Buf *b, const BcModule *mod, TypeId id) {
    if ((size_t)id < (size_t)mod->ntypes &&
        (mod->types[id].kind == (uint32_t)TY_REF_SHARED ||
         mod->types[id].kind == (uint32_t)TY_REF_MUT)) {
        emit_base_type(b, mod, mod->types[id].base);
        buf_str(b, " *");
        return;
    }
    emit_value_type(b, mod, id);
}

static void emit_fn_name(Buf *b, const BcFunction *fn, uint32_t idx) {
    if ((fn->flags & BC_FUNC_EXTERN) != 0) {
        buf_bytes(b, fn->name, fn->name_len);
    } else {
        buf_fmt(b, "ag_fn_%u", (unsigned)idx);
    }
}

static TypeKind bc_kind_of(const BcModule *mod, TypeId id) {
    if ((size_t)id < (size_t)mod->ntypes) {
        return (TypeKind)mod->types[id].kind;
    }
    return (TypeKind)id;
}

static void emit_slot(Buf *b, uint32_t idx, const BcModule *mod, TypeId id) {
    TypeKind k = bc_kind_of(mod, id);
    buf_fmt(b, "ag_s[%u].", (unsigned)idx);
    if ((size_t)id < (size_t)mod->ntypes) {
        const BcTypeDef *td = &mod->types[id];
        if (td->kind == (uint32_t)TY_REF_SHARED ||
            td->kind == (uint32_t)TY_REF_MUT ||
            td->kind == (uint32_t)TY_PTR ||
            td->kind == (uint32_t)TY_PTR_MUT) {
            buf_str(b, "ptr");
            return;
        }
        if (td->kind == (uint32_t)TY_FN_PTR) {
            buf_str(b, "fn");
            return;
        }
        if (td->kind == (uint32_t)TY_FN) {
            buf_str(b, "c_fn");
            return;
        }
        if (td->kind == (uint32_t)TY_SLICE_SHARED ||
            td->kind == (uint32_t)TY_SLICE_MUT) {
            buf_str(b, "slice");
            return;
        }
        if (td->kind == (uint32_t)TY_STRUCT ||
            td->kind == (uint32_t)TY_ENUM ||
            td->kind == (uint32_t)TY_ARRAY) {
            buf_fmt(b, "a%u", (unsigned)id);
            return;
        }
    }
    switch (k) {
    case TY_BOOL: buf_str(b, "b"); break;
    case TY_I32: buf_str(b, "i32"); break;
    case TY_I64: buf_str(b, "i64"); break;
    case TY_U32: buf_str(b, "u32"); break;
    case TY_U64: buf_str(b, "u64"); break;
    case TY_F32: buf_str(b, "f32"); break;
    case TY_F64: buf_str(b, "f64"); break;
    case TY_STR: buf_str(b, "str"); break;
    case TY_CHAN: buf_str(b, "chan"); break;
    case TY_MUTEX: buf_str(b, "mutex"); break;
    case TY_ATOMIC: buf_str(b, "atomic"); break;
    case TY_THREAD: buf_str(b, "thread"); break;
    case TY_BUF: buf_str(b, "buf"); break;
    default: buf_str(b, "ptr"); break;
    }
}

static void emit_zero_slot(Buf *b, uint32_t idx, const BcModule *mod,
                           TypeId id) {
    TypeKind k;
    if ((size_t)id >= (size_t)mod->ntypes) {
        buf_str(b, "0");
        return;
    }
    k = (TypeKind)mod->types[id].kind;
    switch (k) {
    case TY_BOOL:
        buf_fmt(b, "ag_s[%u].b = false;", (unsigned)idx);
        break;
    case TY_I32:
        buf_fmt(b, "ag_s[%u].i32 = 0;", (unsigned)idx);
        break;
    case TY_I64:
        buf_fmt(b, "ag_s[%u].i64 = INT64_C(0);", (unsigned)idx);
        break;
    case TY_U32:
        buf_fmt(b, "ag_s[%u].u32 = 0u;", (unsigned)idx);
        break;
    case TY_U64:
        buf_fmt(b, "ag_s[%u].u64 = UINT64_C(0);", (unsigned)idx);
        break;
    case TY_F32:
        buf_fmt(b, "ag_s[%u].f32 = 0.0f;", (unsigned)idx);
        break;
    case TY_F64:
        buf_fmt(b, "ag_s[%u].f64 = 0.0;", (unsigned)idx);
        break;
    case TY_STR:
        buf_fmt(b, "ag_s[%u].str.ptr = NULL; ag_s[%u].str.len = 0u;",
                (unsigned)idx, (unsigned)idx);
        break;
    case TY_CHAN:
        buf_fmt(b, "ag_s[%u].chan = NULL;", (unsigned)idx);
        break;
    case TY_MUTEX:
        buf_fmt(b, "ag_s[%u].mutex = NULL;", (unsigned)idx);
        break;
    case TY_ATOMIC:
        buf_fmt(b, "ag_s[%u].atomic = NULL;", (unsigned)idx);
        break;
    case TY_THREAD:
        buf_fmt(b, "ag_s[%u].thread = NULL;", (unsigned)idx);
        break;
    case TY_BUF:
        buf_fmt(b, "ag_s[%u].buf = NULL;", (unsigned)idx);
        break;
    case TY_FN:
        buf_fmt(b, "ag_s[%u].c_fn.invoke = NULL; ag_s[%u].c_fn.env = NULL;",
                (unsigned)idx, (unsigned)idx);
        break;
    case TY_STRUCT:
    case TY_ENUM:
    case TY_ARRAY:
        buf_fmt(b, "ag_s[%u].a%u = (ag_ty_%u){0};", (unsigned)idx,
                (unsigned)id, (unsigned)id);
        break;
    case TY_REF_SHARED:
    case TY_REF_MUT:
        buf_fmt(b, "ag_s[%u].ptr = NULL;", (unsigned)idx);
        break;
    default:
        buf_fmt(b, "ag_s[%u].ptr = NULL;", (unsigned)idx);
        break;
    }
}

static void emit_scalar_bits_expr(Buf *b, uint32_t slot,
                                  const BcModule *mod, TypeId id) {
    TypeKind k = bc_kind_of(mod, id);
    switch (k) {
    case TY_BOOL:
        buf_str(b, "((uint64_t)(");
        emit_slot(b, slot, mod, id);
        buf_str(b, " ? 1u : 0u))");
        break;
    case TY_I32: case TY_U32:
        buf_str(b, "((uint64_t)(uint32_t)(");
        emit_slot(b, slot, mod, id);
        buf_str(b, "))");
        break;
    default:
        buf_str(b, "((uint64_t)(");
        emit_slot(b, slot, mod, id);
        buf_str(b, "))");
        break;
    }
}

static void emit_assign_bits(Buf *b, const char *bits_expr, uint32_t slot,
                             const BcModule *mod, TypeId id) {
    TypeKind k = bc_kind_of(mod, id);
    switch (k) {
    case TY_BOOL:
        buf_fmt(b, "    ag_s[%u].b = ((%s) != 0u);\n", (unsigned)slot,
                bits_expr);
        break;
    case TY_I32:
        buf_fmt(b, "    ag_s[%u].i32 = (int32_t)(uint32_t)(%s);\n",
                (unsigned)slot, bits_expr);
        break;
    case TY_I64:
        buf_fmt(b, "    ag_s[%u].i64 = (int64_t)(uint64_t)(%s);\n",
                (unsigned)slot, bits_expr);
        break;
    case TY_U32:
        buf_fmt(b, "    ag_s[%u].u32 = (uint32_t)(%s);\n", (unsigned)slot,
                bits_expr);
        break;
    default:
        buf_fmt(b, "    ag_s[%u].u64 = (uint64_t)(%s);\n", (unsigned)slot,
                bits_expr);
        break;
    }
}

static void emit_address_slot(Buf *b, uint32_t slot, const BcModule *mod,
                              TypeId id) {
    buf_str(b, "&");
    emit_slot(b, slot, mod, id);
}

static unsigned emit_atomic_width(TypeId t) {
    switch ((TypeKind)t) {
    case TY_BOOL: return 8u;
    case TY_I32: case TY_U32: return 32u;
    case TY_I64: case TY_U64: return 64u;
    default: return 0u;
    }
}

static bool emit_type_size(const BcModule *mod, TypeId t, uint32_t *out) {
    TypeLayout tl;
    if (!layout_type(mod, t, &tl) || tl.size > UINT32_MAX) {
        return false;
    }
    *out = tl.size;
    return true;
}

static bool is_ref_kind(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    return mod->types[id].kind == (uint32_t)TY_REF_SHARED ||
           mod->types[id].kind == (uint32_t)TY_REF_MUT;
}

static bool is_slice_kind(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    return mod->types[id].kind == (uint32_t)TY_SLICE_SHARED ||
           mod->types[id].kind == (uint32_t)TY_SLICE_MUT;
}

static bool is_ptr_kind(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    return mod->types[id].kind == (uint32_t)TY_PTR ||
           mod->types[id].kind == (uint32_t)TY_PTR_MUT;
}

static TypeId find_ref_type(const BcModule *mod, TypeId base, bool is_mut) {
    uint32_t i;
    uint32_t want = is_mut ? (uint32_t)TY_REF_MUT : (uint32_t)TY_REF_SHARED;
    for (i = 0; i < mod->ntypes; i++) {
        if (mod->types[i].kind == want && mod->types[i].base == base) {
            return (TypeId)i;
        }
    }
    return TID_INVALID;
}

static bool agg_type_is_aggregate(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    return mod->types[id].kind == (uint32_t)TY_STRUCT ||
           mod->types[id].kind == (uint32_t)TY_ENUM;
}

typedef enum ArrayElemSrc {
    ARR_ELEM_LOCAL = 0,
    ARR_ELEM_DEREF_FIELD = 1
} ArrayElemSrc;

typedef struct SimpleArrayIndex {
    uint32_t nins;
    bool is_push;
    bool is_cast;
    uint32_t local_slot;
    TypeId local_ty;
    uint64_t imm;
} SimpleArrayIndex;

static bool match_simple_array_index(const BcFunction *fn,
                                     const FnAnalysis *an, uint32_t idx_pc,
                                     int32_t start_depth,
                                     SimpleArrayIndex *out) {
    const BcInstr *i0;
    memset(out, 0, sizeof(*out));
    if (idx_pc >= fn->code_len || !an->reachable[idx_pc] ||
        an->edge_target[idx_pc] || an->depth[idx_pc] != start_depth) {
        return false;
    }
    i0 = &fn->code[idx_pc];
    if (i0->op == (uint8_t)BC_PUSH_I64) {
        out->nins = 1u;
        out->is_push = true;
        out->imm = i0->imm;
        return true;
    }
    if (i0->op == (uint8_t)BC_LOAD && i0->operand < fn->local_count) {
        TypeId ty = fn->local_types[i0->operand];
        if (ty == (TypeId)TID_I64) {
            out->nins = 1u;
            out->local_slot = i0->operand;
            out->local_ty = ty;
            return true;
        }
        if ((ty == (TypeId)TID_U64 || ty == (TypeId)TID_U32 ||
             ty == (TypeId)TID_I32) &&
            idx_pc + 1u < fn->code_len &&
            an->reachable[idx_pc + 1u] && !an->edge_target[idx_pc + 1u] &&
            an->depth[idx_pc + 1u] == start_depth + 1 &&
            fn->code[idx_pc + 1u].op == (uint8_t)BC_CAST &&
            (TypeId)fn->code[idx_pc + 1u].operand == (TypeId)TID_I64) {
            out->nins = 2u;
            out->is_cast = true;
            out->local_slot = i0->operand;
            out->local_ty = ty;
            return true;
        }
    }
    return false;
}

/* Emit a fused array element load (with its bounds check unless the verified
 * optimizer proved it redundant) for a directly preceding array source. This
 * avoids copying whole aggregate/array stack values through union temporaries. */
static bool emit_fused_array_get(Buf *b, const BcModule *mod,
                                 const BcFunction *fn, const FnAnalysis *an,
                                 const BcInstr *get_ins, TypeId arr_ty,
                                 ArrayElemSrc src_kind, uint32_t local_slot,
                                 uint32_t ref_slot, TypeId agg_id,
                                 uint32_t field_idx,
                                 const SimpleArrayIndex *idx,
                                 int32_t out_slot, const char *source_path,
                                 uint32_t *last_line) {
    const BcTypeDef *td = &mod->types[arr_ty];
    TypeId et = td->base;
    if ((size_t)et >= (size_t)mod->ntypes) {
        return false;
    }
    if (get_ins->op != (uint8_t)BC_ARRAY_GET &&
        get_ins->op != (uint8_t)BC_ARRAY_GET_NC) {
        return false;
    }
    if (get_ins->line != 0u && get_ins->line != *last_line) {
        buf_fmt(b, "#line %u ", (unsigned)get_ins->line);
        buf_c_path(b, source_path);
        buf_str(b, "\n");
        *last_line = get_ins->line;
    }
    buf_str(b, "    { int64_t ag_i = ");
    if (idx->is_push) {
        buf_fmt(b, "rt_bits_i64(UINT64_C(0x%016" PRIX64 ")); ",
                idx->imm);
    } else if (idx->is_cast) {
        if (idx->local_ty == (TypeId)TID_I32) {
            buf_fmt(b, "rt_bits_i64((uint64_t)(int64_t)ag_l%u); ",
                    (unsigned)idx->local_slot);
        } else {
            buf_fmt(b, "rt_bits_i64((uint64_t)ag_l%u); ",
                    (unsigned)idx->local_slot);
        }
    } else {
        buf_fmt(b, "ag_l%u; ", (unsigned)idx->local_slot);
    }
    if (get_ins->op == (uint8_t)BC_ARRAY_GET) {
        buf_fmt(b, "if (ag_i < 0 || (uint64_t)ag_i >= %uu) rt_trap(RT_TRAP_R0010); ",
                (unsigned)td->array_len);
    }
    emit_value_type(b, mod, et);
    buf_str(b, " ag_t = ");
    if (src_kind == ARR_ELEM_LOCAL) {
        buf_fmt(b, "ag_l%u.d[ag_i]", (unsigned)local_slot);
    } else {
        buf_fmt(b, "((ag_ty_%u *)ag_s[%u].ptr)->f%u.d[ag_i]",
                (unsigned)agg_id, (unsigned)ref_slot, (unsigned)field_idx);
    }
    buf_str(b, "; ");
    emit_slot(b, (uint32_t)out_slot, mod, et);
    buf_str(b, " = ag_t; }\n");
    (void)fn;
    (void)an;
    return true;
}

/* A directly following FIELD_GET/ENUM_TAG/ENUM_PAYLOAD can consume a loaded
 * aggregate without materializing the whole value in a union slot. This keeps
 * generated C small and avoids aggregate copies/aliasing in hot field/loop
 * code while preserving the exact stack-machine semantics. */
static bool agg_fuse_next(const BcModule *mod, const BcFunction *fn,
                          const FnAnalysis *an, uint32_t pc,
                          TypeId agg_type, uint32_t result_slot,
                          BcInstr *out_next) {
    BcInstr n;
    const BcTypeDef *td;
    if (pc + 1u >= fn->code_len || !an->reachable[pc + 1u] ||
        an->edge_target[pc + 1u]) {
        return false;
    }
    n = fn->code[pc + 1u];
    if (n.op != (uint8_t)BC_FIELD_GET && n.op != (uint8_t)BC_ENUM_TAG &&
        n.op != (uint8_t)BC_ENUM_PAYLOAD) {
        return false;
    }
    if (an->depth[pc + 1u] != (int32_t)(result_slot + 1u) ||
        (TypeId)n.operand != agg_type || !agg_type_is_aggregate(mod, agg_type)) {
        return false;
    }
    td = &mod->types[agg_type];
    if (n.op == (uint8_t)BC_FIELD_GET) {
        if (td->kind != (uint32_t)TY_STRUCT || n.imm >= td->nfields) {
            return false;
        }
    } else if (n.op == (uint8_t)BC_ENUM_TAG) {
        if (td->kind != (uint32_t)TY_ENUM) {
            return false;
        }
    } else {
        uint32_t variant = (uint32_t)(n.imm & UINT32_MAX);
        uint32_t field = (uint32_t)(n.imm >> 32);
        if (td->kind != (uint32_t)TY_ENUM || variant >= td->nvariants ||
            field >= td->variants[variant].nfields) {
            return false;
        }
    }
    *out_next = n;
    return true;
}

static bool emit_fused_agg_access(Buf *b, const BcModule *mod,
                                  TypeId agg_type, const BcInstr *next,
                                  bool via_deref, uint32_t ref_slot,
                                  uint32_t local_slot, uint32_t out_slot) {
    const BcTypeDef *td = &mod->types[agg_type];
    bool boxed = layout_type_is_recursive(mod, agg_type);
    bool dot = !via_deref && !boxed;
    TypeId ft;
    const char *field_prefix = dot ? "." : "->";
    buf_str(b, "    { ");
    if (next->op == (uint8_t)BC_FIELD_GET) {
        if (next->imm >= td->nfields) {
            return false;
        }
        ft = td->field_types[next->imm];
    } else if (next->op == (uint8_t)BC_ENUM_TAG) {
        ft = (TypeId)TID_U32;
    } else {
        uint32_t variant = (uint32_t)(next->imm & UINT32_MAX);
        uint32_t field = (uint32_t)(next->imm >> 32);
        if (variant >= td->nvariants ||
            field >= td->variants[variant].nfields) {
            return false;
        }
        ft = td->variants[variant].field_types[field];
    }
    if ((size_t)ft >= (size_t)mod->ntypes) {
        return false;
    }
    emit_value_type(b, mod, ft);
    buf_str(b, " ag_t = ");
    if (via_deref) {
        if (boxed) {
            buf_fmt(b, " (*(ag_ty_%u *)ag_s[%u].ptr)",
                    (unsigned)agg_type, (unsigned)ref_slot);
        } else {
            buf_fmt(b, " ((ag_ty_%u *)ag_s[%u].ptr)",
                    (unsigned)agg_type, (unsigned)ref_slot);
        }
    } else if (boxed) {
        buf_fmt(b, " ag_l%u", (unsigned)local_slot);
    } else {
        buf_fmt(b, " ag_l%u", (unsigned)local_slot);
    }
    if (next->op == (uint8_t)BC_FIELD_GET) {
        buf_fmt(b, "%sf%u", field_prefix, (unsigned)next->imm);
    } else if (next->op == (uint8_t)BC_ENUM_TAG) {
        buf_fmt(b, "%stag", field_prefix);
    } else {
        uint32_t variant = (uint32_t)(next->imm & UINT32_MAX);
        uint32_t field = (uint32_t)(next->imm >> 32);
        buf_fmt(b, "%su.v%u.f%u", field_prefix, (unsigned)variant,
                (unsigned)field);
    }
    buf_str(b, "; ");
    emit_slot(b, out_slot, mod, ft);
    buf_str(b, " = ag_t; }\n");
    return true;
}

/* ------------------------------------------------------------------ */
/* Emitting                                                             */
/* ------------------------------------------------------------------ */

static uint64_t bits_to_u64(uint64_t u) {
    return u;
}

static int64_t bits_to_i64(uint64_t u) {
    int64_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static bool op_is_flagged_arith(BcOp op) {
    switch (op) {
    case BC_NEG_I32: case BC_NEG_I64:
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
    case BC_DIV_U64: case BC_MOD_U64:
        return true;
    default:
        return false;
    }
}

static bool instr_may_trap(const BcInstr *ins) {
    BcOp op = (BcOp)ins->op;
    if (op_is_flagged_arith(op) &&
        (ins->operand & BC_OPF_NOCHECK) != 0) {
        return false;
    }
    switch (op) {
    case BC_NEG_I32: case BC_NEG_I64:
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_DIV_U64: case BC_MOD_U64:
    case BC_SHL_I32: case BC_SHL_I64:
    case BC_SHL_U32: case BC_SHL_U64:
    case BC_SHR_I32: case BC_SHR_I64:
    case BC_SHR_U32: case BC_SHR_U64:
    case BC_CALL: case BC_CALL_BUILTIN: case BC_CALL_INDIRECT: case BC_SPAWN:
    case BC_SCOPE_ENTER: case BC_SCOPE_EXIT: case BC_SCOPE_TRACK:
    case BC_SELECT_BEGIN: case BC_SELECT_ARM: case BC_SELECT_RUN:
    case BC_CONTRACT_CHECK: case BC_TRAP_INTERNAL:
    case BC_ARRAY_GET: case BC_ARRAY_SET_LOCAL:
    case BC_STR_GET: case BC_STR_FROM:
    case BC_SLOT_LOAD: case BC_SLOT_STORE:
    case BC_MAKE_SLICE: case BC_SLICE_NEW: case BC_SLICE_GET:
    case BC_SLICE_SET: case BC_SLICE_RANGE:
    case BC_DEREF_LOAD: case BC_DEREF_STORE:
    case BC_PTR_ADD: case BC_PTR_SUB:
    case BC_THROW:
    case BC_MAKE_CLOSURE: case BC_CALL_FN:
        return true;
    default:
        return false;
    }
}

static bool module_has_throw(const BcModule *mod) {
    uint32_t fi;
    uint32_t ci;
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        for (ci = 0; ci < fn->code_len; ci++) {
            if ((BcOp)fn->code[ci].op == BC_THROW) {
                return true;
            }
        }
    }
    return false;
}

static bool module_uses_slot_get_opt(const BcModule *mod) {
    uint32_t fi;
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        uint32_t ci;
        bool raw_hit = false;
        FnAnalysis an;
        const char *analysis_err = NULL;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (ci = 0; ci < fn->code_len; ci++) {
            if (fn->code[ci].op == (uint8_t)BC_SLOT_GET_OPT) {
                raw_hit = true;
                break;
            }
        }
        if (!raw_hit) {
            continue;
        }
        if (!analyze_function(mod, fn, &an, &analysis_err)) {
            /* The function emitter reports the analysis error; keep the
             * sentinel available in case emission still reaches a use. */
            return true;
        }
        for (ci = 0; ci < fn->code_len; ci++) {
            if (an.reachable[ci] &&
                fn->code[ci].op == (uint8_t)BC_SLOT_GET_OPT) {
                analysis_free(&an);
                return true;
            }
        }
        analysis_free(&an);
    }
    return false;
}

static bool emit_type_def(Buf *b, const BcModule *mod, TypeId id,
                          uint8_t *state, const char **err) {
    const BcTypeDef *td;
    TypeLayout body;
    bool rec;
    uint32_t j;
    if ((size_t)id >= (size_t)mod->ntypes) {
        *err = "type id out of range while emitting C";
        return false;
    }
    td = &mod->types[id];
    if (td->kind != (uint32_t)TY_STRUCT &&
        td->kind != (uint32_t)TY_ENUM) {
        return true;
    }
    if (state[id] == 2u) {
        return true;
    }
    if (state[id] == 1u) {
        *err = "unexpected non-recursive type cycle in C emitter";
        return false;
    }
    state[id] = 1u;
    if (td->kind == (uint32_t)TY_STRUCT) {
        for (j = 0; j < td->nfields; j++) {
            TypeId ft = td->field_types[j];
            if ((size_t)ft < (size_t)mod->ntypes &&
                (mod->types[ft].kind == (uint32_t)TY_STRUCT ||
                 mod->types[ft].kind == (uint32_t)TY_ENUM) &&
                !layout_type_is_recursive(mod, ft)) {
                if (!emit_type_def(b, mod, ft, state, err)) {
                    return false;
                }
            }
        }
    } else {
        for (j = 0; j < td->nvariants; j++) {
            const BcVariantDef *vd = &td->variants[j];
            uint32_t k;
            for (k = 0; k < vd->nfields; k++) {
                TypeId ft = vd->field_types[k];
                if ((size_t)ft < (size_t)mod->ntypes &&
                    (mod->types[ft].kind == (uint32_t)TY_STRUCT ||
                     mod->types[ft].kind == (uint32_t)TY_ENUM) &&
                    !layout_type_is_recursive(mod, ft)) {
                    if (!emit_type_def(b, mod, ft, state, err)) {
                        return false;
                    }
                }
            }
        }
    }
    rec = layout_type_is_recursive(mod, id);
    if (!layout_aggregate_body(mod, id, &body)) {
        *err = "invalid aggregate body layout";
        return false;
    }
    if (td->kind == (uint32_t)TY_STRUCT) {
        if (rec) {
            buf_fmt(b, "struct ag_ty_%u {\n", (unsigned)id);
        } else {
            buf_fmt(b, "typedef struct ag_ty_%u {\n", (unsigned)id);
        }
        for (j = 0; j < td->nfields; j++) {
            buf_str(b, "    ");
            emit_value_type(b, mod, td->field_types[j]);
            buf_fmt(b, " f%u;\n", (unsigned)j);
        }
        if (rec) {
            buf_fmt(b, "};\n");
            buf_fmt(b, "_Static_assert(sizeof(struct ag_ty_%u) == %uu, "
                      "\"struct body layout\");\n",
                    (unsigned)id, (unsigned)body.size);
            buf_fmt(b, "_Static_assert(sizeof(ag_ty_%u) == %uu, "
                      "\"recursive aggregate layout\");\n",
                    (unsigned)id, (unsigned)AEGIR_LAYOUT_PTR_SIZE);
        } else {
            buf_fmt(b, "} ag_ty_%u;\n", (unsigned)id);
            buf_fmt(b, "_Static_assert(sizeof(ag_ty_%u) == %uu, "
                      "\"struct layout\");\n",
                    (unsigned)id, (unsigned)body.size);
        }
        for (j = 0; j < td->nfields; j++) {
            uint32_t off = 0;
            if (!layout_struct_field(mod, id, j, &off, NULL)) {
                *err = "invalid struct field layout";
                return false;
            }
            if (rec) {
                buf_fmt(b, "_Static_assert(offsetof(struct ag_ty_%u, f%u) "
                          "== %uu, \"field offset\");\n",
                        (unsigned)id, (unsigned)j, (unsigned)off);
            } else {
                buf_fmt(b, "_Static_assert(offsetof(ag_ty_%u, f%u) == %uu, "
                          "\"field offset\");\n",
                        (unsigned)id, (unsigned)j, (unsigned)off);
            }
        }
    } else {
        uint32_t v;
        if (rec) {
            buf_fmt(b, "struct ag_ty_%u {\n    uint32_t tag;\n"
                      "    union {\n", (unsigned)id);
        } else {
            buf_fmt(b, "typedef struct ag_ty_%u {\n    uint32_t tag;\n"
                      "    union {\n", (unsigned)id);
        }
        for (v = 0; v < td->nvariants; v++) {
            const BcVariantDef *vd = &td->variants[v];
            uint32_t k;
            buf_str(b, "        struct {\n");
            if (vd->nfields == 0) {
                buf_str(b, "            uint8_t d;\n");
            } else {
                for (k = 0; k < vd->nfields; k++) {
                    buf_str(b, "            ");
                    emit_value_type(b, mod, vd->field_types[k]);
                    buf_fmt(b, " f%u;\n", (unsigned)k);
                }
            }
            buf_fmt(b, "        } v%u;\n", (unsigned)v);
        }
        buf_str(b, "    } u;\n");
        if (rec) {
            buf_fmt(b, "};\n");
            buf_fmt(b, "_Static_assert(sizeof(struct ag_ty_%u) == %uu, "
                      "\"enum body layout\");\n",
                    (unsigned)id, (unsigned)body.size);
            buf_fmt(b, "_Static_assert(sizeof(ag_ty_%u) == %uu, "
                      "\"recursive aggregate layout\");\n",
                    (unsigned)id, (unsigned)AEGIR_LAYOUT_PTR_SIZE);
            buf_fmt(b, "_Static_assert(offsetof(struct ag_ty_%u, tag) == "
                      "0u, \"enum tag\");\n", (unsigned)id);
        } else {
            buf_fmt(b, "} ag_ty_%u;\n", (unsigned)id);
            buf_fmt(b, "_Static_assert(sizeof(ag_ty_%u) == %uu, "
                      "\"enum layout\");\n",
                    (unsigned)id, (unsigned)body.size);
            buf_fmt(b, "_Static_assert(offsetof(ag_ty_%u, tag) == 0u, "
                      "\"enum tag\");\n", (unsigned)id);
        }
    }
    state[id] = 2u;
    return true;
}

static bool c_defined_here(const BcModule *mod, const EmitCOptions *opts,
                           uint32_t idx) {
    const BcFunction *fn = &mod->funcs[idx];
    if ((fn->flags & BC_FUNC_EXTERN) != 0) {
        return false;
    }
    if (opts != NULL && opts->emit_defs != NULL) {
        return opts->emit_defs[idx];
    }
    return true;
}

static bool module_has_fn_ptr(const BcModule *mod) {
    uint32_t i;
    for (i = 0; i < mod->ntypes; i++) {
        if (mod->types[i].kind == (uint32_t)TY_FN_PTR) {
            return true;
        }
    }
    return false;
}

static void emit_struct_c_name(Buf *b, const BcModule *mod,
                               const Program *prog, TypeId id) {
    if ((size_t)id < (size_t)mod->ntypes && mod->types[id].name != NULL &&
        mod->types[id].name_len > 0) {
        buf_bytes(b, mod->types[id].name, mod->types[id].name_len);
        return;
    }
    if (prog != NULL && (size_t)id < prog->ntypes &&
        prog->types[id].st != NULL && prog->types[id].st->name.len > 0) {
        buf_bytes(b, (const char *)prog->types[id].st->name.data,
                  prog->types[id].st->name.len);
        return;
    }
    buf_fmt(b, "ag_ty_%u", (unsigned)id);
}

static bool emit_c_abi_type(Buf *b, const BcModule *mod,
                            const Program *prog, TypeId id,
                            const char **err) {
    const BcTypeDef *td;
    if ((size_t)id >= (size_t)mod->ntypes) {
        *err = "C ABI type out of range";
        return false;
    }
    td = &mod->types[id];
    switch ((TypeKind)td->kind) {
    case TY_VOID: buf_str(b, "void"); return true;
    case TY_BOOL: buf_str(b, "bool"); return true;
    case TY_I32: buf_str(b, "int32_t"); return true;
    case TY_I64: buf_str(b, "int64_t"); return true;
    case TY_U32: buf_str(b, "uint32_t"); return true;
    case TY_U64: buf_str(b, "uint64_t"); return true;
    case TY_F32: buf_str(b, "float"); return true;
    case TY_F64: buf_str(b, "double"); return true;
    case TY_STR: buf_str(b, "ag_str"); return true;
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
        buf_str(b, "ag_slice");
        return true;
    case TY_STRUCT:
        emit_struct_c_name(b, mod, prog, id);
        return true;
    case TY_FN_PTR:
        buf_fmt(b, "ag_cbtype_%u", (unsigned)id);
        return true;
    case TY_PTR:
    case TY_PTR_MUT:
    case TY_REF_SHARED:
    case TY_REF_MUT: {
        bool is_const = td->kind == (uint32_t)TY_PTR ||
                        td->kind == (uint32_t)TY_REF_SHARED;
        if ((size_t)td->base >= (size_t)mod->ntypes) {
            *err = "C ABI pointer base out of range";
            return false;
        }
        if (is_const) {
            buf_str(b, "const ");
        }
        if (td->base == (TypeId)TID_VOID) {
            buf_str(b, "void");
        } else if (!emit_c_abi_type(b, mod, prog, td->base, err)) {
            return false;
        }
        buf_str(b, " *");
        return true;
    }
    default:
        *err = "type is not C ABI representable";
        return false;
    }
}

static void mark_c_abi_structs(const BcModule *mod, TypeId id, uint8_t *mark,
                               uint8_t *visiting) {
    const BcTypeDef *td;
    uint32_t j;
    if ((size_t)id >= (size_t)mod->ntypes) {
        return;
    }
    td = &mod->types[id];
    if (td->kind == (uint32_t)TY_STRUCT) {
        mark[id] = 1u;
        if (visiting[id] != 0u) {
            return;
        }
        visiting[id] = 1u;
        if (td->field_types != NULL) {
            for (j = 0; j < td->nfields; j++) {
                mark_c_abi_structs(mod, td->field_types[j], mark, visiting);
            }
        }
        visiting[id] = 0u;
        return;
    }
    if (td->kind == (uint32_t)TY_PTR || td->kind == (uint32_t)TY_PTR_MUT ||
        td->kind == (uint32_t)TY_REF_SHARED ||
        td->kind == (uint32_t)TY_REF_MUT) {
        mark_c_abi_structs(mod, td->base, mark, visiting);
        return;
    }
    if (td->kind == (uint32_t)TY_FN_PTR) {
        mark_c_abi_structs(mod, td->base, mark, visiting);
        if (td->field_types != NULL) {
            for (j = 0; j < td->nfields; j++) {
                mark_c_abi_structs(mod, td->field_types[j], mark, visiting);
            }
        }
        return;
    }
    if (td->kind == (uint32_t)TY_ARRAY) {
        mark_c_abi_structs(mod, td->base, mark, visiting);
    }
}

static uint8_t *collect_c_abi_structs(const BcModule *mod,
                                      const Program *prog) {
    uint8_t *mark;
    uint8_t *visiting;
    uint32_t i;
    mark = (uint8_t *)calloc(mod->ntypes == 0 ? 1u : mod->ntypes, 1u);
    visiting = (uint8_t *)calloc(mod->ntypes == 0 ? 1u : mod->ntypes, 1u);
    if (mark == NULL || visiting == NULL) {
        free(mark);
        free(visiting);
        return NULL;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if ((fn->flags & (BC_FUNC_EXTERN | BC_FUNC_EXPORT)) == 0) {
            continue;
        }
        mark_c_abi_structs(mod, fn->ret_type, mark, visiting);
        for (j = 0; j < fn->nparams && j < fn->local_count; j++) {
            mark_c_abi_structs(mod, fn->local_types[j], mark, visiting);
        }
    }
    for (i = 0; i < mod->ntypes; i++) {
        if (mod->types[i].kind == (uint32_t)TY_FN_PTR) {
            mark_c_abi_structs(mod, (TypeId)i, mark, visiting);
        }
    }
    if (prog != NULL) {
        for (i = 0; i < mod->ntypes && (size_t)i < prog->ntypes; i++) {
            if (prog->types[i].kind == TY_STRUCT && prog->types[i].st != NULL &&
                prog->types[i].st->repr_c) {
                mark_c_abi_structs(mod, (TypeId)i, mark, visiting);
            }
        }
    }
    free(visiting);
    return mark;
}

static bool emit_c_callback_typedefs(Buf *b, const BcModule *mod,
                                     const Program *prog,
                                     const char **err) {
    uint32_t i;
    for (i = 0; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        uint32_t j;
        if (td->kind != (uint32_t)TY_FN_PTR) {
            continue;
        }
        buf_str(b, "typedef ");
        if (!emit_c_abi_type(b, mod, prog, td->base, err)) {
            return false;
        }
        buf_fmt(b, " (*ag_cbtype_%u)(", (unsigned)i);
        if (td->nfields == 0) {
            buf_str(b, "void");
        } else {
            for (j = 0; j < td->nfields; j++) {
                if (j > 0) {
                    buf_str(b, ", ");
                }
                if (!emit_c_abi_type(b, mod, prog, td->field_types[j], err)) {
                    return false;
                }
            }
        }
        buf_str(b, ");\n");
        buf_str(b, "#if !defined(__cplusplus) && defined(__STDC_VERSION__) && "
                   "__STDC_VERSION__ >= 201112L\n");
        buf_fmt(b, "_Static_assert(sizeof(ag_cbtype_%u) == %uu, "
                   "\"Aegir function pointer layout\");\n",
                (unsigned)i, (unsigned)AEGIR_LAYOUT_PTR_SIZE);
        buf_str(b, "#endif\n");
    }
    return true;
}

static bool emit_c_ffi_decls(Buf *b, const BcModule *mod,
                             const Program *prog, const char **err) {
    uint8_t *mark = collect_c_abi_structs(mod, prog);
    uint32_t i;
    bool any_alias = false;
    if (mark == NULL) {
        *err = "out of memory emitting FFI declarations";
        return false;
    }
    for (i = 0; i < mod->ntypes; i++) {
        if (mark[i] != 0u && mod->types[i].kind == (uint32_t)TY_STRUCT &&
            mod->types[i].name != NULL && mod->types[i].name_len > 0) {
            buf_str(b, "typedef ag_ty_");
            buf_fmt(b, "%u ", (unsigned)i);
            buf_bytes(b, mod->types[i].name, mod->types[i].name_len);
            buf_str(b, ";\n");
            any_alias = true;
        }
    }
    if (any_alias) {
        buf_str(b, "\n");
    }
    free(mark);
    {
        size_t before = b->len;
        if (!emit_c_callback_typedefs(b, mod, prog, err)) {
            return false;
        }
        if (b->len > before && b->len > 0 && b->data[b->len - 1u] == '\n') {
            buf_str(b, "\n");
        }
    }
    return true;
}

static bool emit_c_abi_param_list(Buf *b, const BcModule *mod,
                                  const Program *prog, const BcFunction *fn,
                                  const char *prefix, const char **err) {
    uint32_t j;
    if (fn->nparams == 0) {
        buf_str(b, "void");
        return true;
    }
    for (j = 0; j < fn->nparams; j++) {
        if (j > 0) {
            buf_str(b, ", ");
        }
        if (!emit_c_abi_type(b, mod, prog, fn->local_types[j], err)) {
            return false;
        }
        buf_fmt(b, " %s%u", prefix, (unsigned)j);
    }
    return true;
}

static bool type_is_c_ptr_like(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    return mod->types[id].kind == (uint32_t)TY_PTR ||
           mod->types[id].kind == (uint32_t)TY_PTR_MUT ||
           mod->types[id].kind == (uint32_t)TY_REF_SHARED ||
           mod->types[id].kind == (uint32_t)TY_REF_MUT;
}

static bool type_is_c_fn_ptr(const BcModule *mod, TypeId id) {
    return (size_t)id < (size_t)mod->ntypes &&
           mod->types[id].kind == (uint32_t)TY_FN_PTR;
}

/* Emit an internal-slot expression converted to the C ABI parameter type. */
static bool emit_slot_as_c_abi_arg(Buf *b, const BcModule *mod, TypeId ty,
                                   uint32_t slot, const char **err) {
    if (type_is_c_ptr_like(mod, ty)) {
        buf_str(b, "(");
        if (!emit_c_abi_type(b, mod, NULL, ty, err)) {
            return false;
        }
        buf_str(b, ")");
        emit_slot(b, slot, mod, ty);
        return true;
    }
    if (type_is_c_fn_ptr(mod, ty)) {
        buf_fmt(b, "(ag_cbtype_%u)", (unsigned)ty);
        emit_slot(b, slot, mod, ty);
        return true;
    }
    emit_slot(b, slot, mod, ty);
    return true;
}

/* Emit a C ABI parameter expression converted to the internal value type. */
static bool emit_c_abi_param_as_internal(Buf *b, const BcModule *mod,
                                         TypeId ty, const char *expr,
                                         const char **err) {
    if (type_is_c_ptr_like(mod, ty)) {
        buf_str(b, "(void *)(uintptr_t)");
        buf_str(b, expr);
        return true;
    }
    if (type_is_c_fn_ptr(mod, ty)) {
        buf_fmt(b, "(ag_generic_fn)%s", expr);
        return true;
    }
    (void)err;
    buf_str(b, expr);
    return true;
}

static bool emit_internal_return_to_c(Buf *b, const BcModule *mod,
                                      TypeId ty, const char *expr,
                                      const char **err) {
    if (type_is_c_ptr_like(mod, ty)) {
        buf_str(b, "return (");
        if (!emit_c_abi_type(b, mod, NULL, ty, err)) {
            return false;
        }
        buf_fmt(b, ")(uintptr_t)%s;\n", expr);
        return true;
    }
    if (type_is_c_fn_ptr(mod, ty)) {
        buf_fmt(b, "return (ag_cbtype_%u)%s;\n", (unsigned)ty, expr);
        return true;
    }
    buf_fmt(b, "return %s;\n", expr);
    return true;
}

static bool emit_cb_invoke_helpers(Buf *b, const BcModule *mod,
                                   const char **err) {
    uint32_t i;
    uint8_t *used = (uint8_t *)calloc(mod->ntypes == 0 ? 1u : mod->ntypes, 1u);
    if (used == NULL) {
        *err = "out of memory emitting callback invoke helpers";
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            if ((BcOp)fn->code[pc].op == BC_CALL_INDIRECT &&
                fn->code[pc].operand < mod->ntypes) {
                used[fn->code[pc].operand] = 1u;
            }
        }
    }
    for (i = 0; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        uint32_t j;
        if (td->kind != (uint32_t)TY_FN_PTR || used[i] == 0u) {
            continue;
        }
        buf_str(b, "static ");
        emit_value_type(b, mod, td->base);
        buf_fmt(b, " ag_fninvoke_%u(ag_generic_fn ag_fn", (unsigned)i);
        for (j = 0; j < td->nfields; j++) {
            buf_str(b, ", ");
            emit_value_type(b, mod, td->field_types[j]);
            buf_fmt(b, " ag_p%u", (unsigned)j);
        }
        buf_str(b, ") {\n");
        buf_str(b, "    if (ag_fn == NULL) rt_trap(RT_TRAP_R0014);\n");
        if (td->base == (TypeId)TID_VOID) {
            buf_fmt(b, "    ((ag_cbtype_%u)ag_fn)(", (unsigned)i);
        } else {
            buf_str(b, "    ");
            if (!emit_c_abi_type(b, mod, NULL, td->base, err)) {
                return false;
            }
            buf_fmt(b, " ag_r = ((ag_cbtype_%u)ag_fn)(", (unsigned)i);
        }
        for (j = 0; j < td->nfields; j++) {
            TypeId pt = td->field_types[j];
            if (j > 0) {
                buf_str(b, ", ");
            }
            if (type_is_c_ptr_like(mod, pt)) {
                buf_str(b, "(");
                if (!emit_c_abi_type(b, mod, NULL, pt, err)) {
                    return false;
                }
                buf_fmt(b, ")ag_p%u", (unsigned)j);
            } else if (type_is_c_fn_ptr(mod, pt)) {
                buf_fmt(b, "(ag_cbtype_%u)ag_p%u", (unsigned)pt, (unsigned)j);
            } else {
                buf_fmt(b, "ag_p%u", (unsigned)j);
            }
        }
        buf_str(b, ");\n");
        if (td->base != (TypeId)TID_VOID) {
            if (type_is_c_ptr_like(mod, td->base)) {
                buf_str(b, "    return (void *)(uintptr_t)ag_r;\n");
            } else if (type_is_c_fn_ptr(mod, td->base)) {
                buf_str(b, "    return (ag_generic_fn)ag_r;\n");
            } else {
                buf_str(b, "    return ag_r;\n");
            }
        }
        buf_str(b, "}\n\n");
    }
    free(used);
    return true;
}

static bool emit_cb_trampolines(Buf *b, const BcModule *mod,
                                const char **err) {
    uint8_t *used;
    uint32_t i;
    used = (uint8_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs, 1u);
    if (used == NULL) {
        *err = "out of memory emitting callback trampolines";
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            if ((BcOp)fn->code[pc].op == BC_PUSH_FN &&
                fn->code[pc].operand < mod->nfuncs) {
                used[fn->code[pc].operand] = 1u;
            }
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *target;
        uint32_t j;
        if (used[i] == 0u) {
            continue;
        }
        target = &mod->funcs[i];
        buf_str(b, "static ");
        if (!emit_c_abi_type(b, mod, NULL, target->ret_type, err)) {
            free(used);
            return false;
        }
        buf_fmt(b, " ag_cb_trampoline_%u(", (unsigned)i);
        if (!emit_c_abi_param_list(b, mod, NULL, target, "ag_a", err)) {
            free(used);
            return false;
        }
        buf_str(b, ") {\n");
        if ((target->flags & BC_FUNC_EXTERN) != 0) {
            if (target->ret_type != (TypeId)TID_VOID) {
                buf_str(b, "    return ");
            } else {
                buf_str(b, "    ");
            }
            buf_fmt(b, "%.*s(", (int)target->name_len,
                    (const char *)target->name);
            for (j = 0; j < target->nparams; j++) {
                if (j > 0) {
                    buf_str(b, ", ");
                }
                buf_fmt(b, "ag_a%u", (unsigned)j);
            }
            buf_str(b, ");\n");
        } else if (target->ret_type == (TypeId)TID_VOID) {
            buf_fmt(b, "    ag_fn_%u(", (unsigned)i);
            for (j = 0; j < target->nparams; j++) {
                if (j > 0) {
                    buf_str(b, ", ");
                }
                if (!emit_c_abi_param_as_internal(
                        b, mod, target->local_types[j], "ag_a", err)) {
                    free(used);
                    return false;
                }
                buf_fmt(b, "%u", (unsigned)j);
            }
            buf_str(b, ");\n");
        } else {
            buf_str(b, "    ");
            emit_value_type(b, mod, target->ret_type);
            buf_fmt(b, " ag_res = ag_fn_%u(", (unsigned)i);
            for (j = 0; j < target->nparams; j++) {
                if (j > 0) {
                    buf_str(b, ", ");
                }
                if (!emit_c_abi_param_as_internal(
                        b, mod, target->local_types[j], "ag_a", err)) {
                    free(used);
                    return false;
                }
                buf_fmt(b, "%u", (unsigned)j);
            }
            buf_str(b, ");\n");
            if (!emit_internal_return_to_c(b, mod, target->ret_type,
                                           "ag_res", err)) {
                free(used);
                return false;
            }
        }
        buf_str(b, "}\n\n");
    }
    free(used);
    return true;
}

static bool emit_export_wrappers(Buf *b, const BcModule *mod,
                                 const char **err) {
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if ((fn->flags & BC_FUNC_EXPORT) == 0) {
            continue;
        }
        if (!emit_c_abi_type(b, mod, NULL, fn->ret_type, err)) {
            return false;
        }
        buf_str(b, " ");
        buf_bytes(b, fn->name, fn->name_len);
        buf_str(b, "(");
        if (!emit_c_abi_param_list(b, mod, NULL, fn, "ag_a", err)) {
            return false;
        }
        buf_str(b, ") {\n");
        if (fn->ret_type == (TypeId)TID_VOID) {
            buf_fmt(b, "    ag_fn_%u(", (unsigned)i);
        } else {
            buf_str(b, "    ");
            emit_value_type(b, mod, fn->ret_type);
            buf_fmt(b, " ag_res = ag_fn_%u(", (unsigned)i);
        }
        for (j = 0; j < fn->nparams; j++) {
            if (j > 0) {
                buf_str(b, ", ");
            }
            if (!emit_c_abi_param_as_internal(
                    b, mod, fn->local_types[j], "ag_a", err)) {
                return false;
            }
            buf_fmt(b, "%u", (unsigned)j);
        }
        buf_str(b, ");\n");
        if (fn->ret_type != (TypeId)TID_VOID) {
            if (!emit_internal_return_to_c(b, mod, fn->ret_type, "ag_res",
                                           err)) {
                return false;
            }
        }
        buf_str(b, "}\n\n");
    }
    return true;
}

static bool emit_closure_support(Buf *b, const BcModule *mod,
                                 const char **err) {
    uint32_t nf = mod->nfuncs;
    bool *used = NULL;
    uint32_t *ncaps = NULL;
    uint32_t *ftypes = NULL;
    uint32_t fi;
    uint32_t i;
    if (nf == 0) {
        return true;
    }
    used = (bool *)calloc(nf, sizeof(bool));
    ncaps = (uint32_t *)calloc(nf, sizeof(uint32_t));
    ftypes = (uint32_t *)calloc(nf, sizeof(uint32_t));
    if (used == NULL || ncaps == NULL || ftypes == NULL) {
        free(used);
        free(ncaps);
        free(ftypes);
        *err = "out of memory emitting closures";
        return false;
    }
    for (fi = 0; fi < nf; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            uint32_t target;
            uint32_t ncap;
            TypeId ft;
            if ((BcOp)fn->code[pc].op != BC_MAKE_CLOSURE) {
                continue;
            }
            target = fn->code[pc].operand;
            ncap = BC_CLOSURE_IMM_NCAP(fn->code[pc].imm);
            ft = BC_CLOSURE_IMM_TYPE(fn->code[pc].imm);
            if (target >= nf || ft >= mod->ntypes) {
                *err = "invalid closure target in C emitter";
                free(used);
                free(ncaps);
                free(ftypes);
                return false;
            }
            if (used[target] &&
                (ncaps[target] != ncap || ftypes[target] != (uint32_t)ft)) {
                *err = "conflicting closure target in C emitter";
                free(used);
                free(ncaps);
                free(ftypes);
                return false;
            }
            used[target] = true;
            ncaps[target] = ncap;
            ftypes[target] = (uint32_t)ft;
        }
    }
    for (i = 0; i < nf; i++) {
        const BcFunction *target;
        const BcTypeDef *ftd;
        uint32_t ncap;
        uint32_t nexp;
        uint32_t j;
        if (!used[i]) {
            continue;
        }
        target = &mod->funcs[i];
        ftd = &mod->types[ftypes[i]];
        ncap = ncaps[i];
        nexp = ftd->nfields;
        if (ncap > 0) {
            buf_fmt(b, "typedef struct ag_env_%u {\n", (unsigned)i);
            for (j = 0; j < ncap; j++) {
                buf_str(b, "    ");
                emit_value_type(b, mod, target->local_types[nexp + j]);
                buf_fmt(b, " c%u;\n", (unsigned)j);
            }
            buf_fmt(b, "} ag_env_%u;\n", (unsigned)i);
        }
        buf_fmt(b, "static void ag_invoke_%u(void *envp, const void *const *args, void *ret) {\n",
                (unsigned)i);
        buf_str(b, "    (void)envp; (void)args; (void)ret;\n");
        for (j = 0; j < nexp; j++) {
            TypeId pt = ftd->field_types[j];
            buf_str(b, "    ");
            emit_value_type(b, mod, pt);
            buf_fmt(b, " ag_a%u; memcpy(&ag_a%u, args[%u], sizeof(ag_a%u));\n",
                    (unsigned)j, (unsigned)j, (unsigned)j, (unsigned)j);
        }
        for (j = 0; j < ncap; j++) {
            TypeId ct = target->local_types[nexp + j];
            buf_str(b, "    ");
            emit_value_type(b, mod, ct);
            buf_fmt(b, " ag_c%u = ((const ag_env_%u *)envp)->c%u;\n",
                    (unsigned)j, (unsigned)i, (unsigned)j);
        }
        if (ftd->base != (TypeId)TID_VOID) {
            buf_str(b, "    ");
            emit_value_type(b, mod, (TypeId)ftd->base);
            buf_str(b, " ag_r = ");
        } else {
            buf_str(b, "    ");
        }
        emit_fn_name(b, target, i);
        buf_str(b, "(");
        for (j = 0; j < nexp; j++) {
            buf_fmt(b, "%sag_a%u", j == 0 ? "" : ", ", (unsigned)j);
        }
        for (j = 0; j < ncap; j++) {
            buf_fmt(b, "%sag_c%u", (nexp == 0 && j == 0) ? "" : ", ",
                    (unsigned)j);
        }
        buf_str(b, ");\n");
        if (ftd->base != (TypeId)TID_VOID) {
            buf_str(b, "    memcpy(ret, &ag_r, sizeof(ag_r));\n");
        }
        buf_str(b, "}\n\n");
    }
    free(used);
    free(ncaps);
    free(ftypes);
    return true;
}

static bool emit_module_impl(const BcModule *mod, const EmitCOptions *opts,
                             Buf *b, const char **err) {
    uint32_t i;
    bool *spawn_used = NULL;
    const char *source_path =
        (opts != NULL && opts->source_path != NULL) ? opts->source_path
                                                   : "<unknown>";
    bool trap_frames = opts != NULL && opts->trap_frames;
    bool split = opts != NULL && opts->emit_defs != NULL;
    bool emit_main = !split || (opts != NULL && opts->emit_main);
    bool define_globals = !split || (opts != NULL && opts->define_globals);
    bool has_fn = module_has_fn_ptr(mod);
    bool track_frames = trap_frames || module_has_throw(mod);

    buf_str(b, "/* Generated by Aegir M3 C backend. Do not edit. */\n");
    buf_str(b, "#include <stdbool.h>\n#include <stddef.h>\n"
               "#include <stdint.h>\n#include <stdatomic.h>\n"
               "#include <string.h>\n"
               "#include \"rt.h\"\n");
    /* Keep explicit control-flow guards as branches on GCC: converting them
     * to conditional moves lengthens dependency chains in tight loops.
     * Other C11 compilers ignore the guarded pragma. */
    buf_str(b, "#if defined(__GNUC__) && !defined(__clang__)\n"
               "#pragma GCC optimize (\"no-if-conversion\", \"no-unroll-loops\")\n"
               "#endif\n\n");

    if (mod->ntypes < AEGIR_BUILTIN_TYPE_COUNT) {
        *err = "module missing builtin type table";
        return false;
    }
    buf_str(b, "typedef struct ag_str { const uint8_t *ptr; uint32_t len; } ag_str;\n");
    buf_fmt(b, "_Static_assert(sizeof(ag_str) == %uu, \"ag_str layout\");\n",
            (unsigned)AEGIR_LAYOUT_STR_SIZE);
    buf_str(b, "typedef struct ag_slice { void *ptr; uint64_t len; } ag_slice;\n");
    buf_fmt(b, "_Static_assert(sizeof(ag_slice) == %uu, \"ag_slice layout\");\n",
            (unsigned)(AEGIR_LAYOUT_PTR_SIZE * 2u));
    if (has_fn) {
        buf_str(b, "typedef void (*ag_generic_fn)(void);\n");
        buf_fmt(b, "_Static_assert(sizeof(ag_generic_fn) == %uu, "
                   "\"ag_generic_fn layout\");\n",
                (unsigned)AEGIR_LAYOUT_PTR_SIZE);
    }
    buf_str(b, "typedef struct ag_fn { void (*invoke)(void *env, const void *const *args, void *ret); void *env; } ag_fn;\n");
    buf_str(b, "_Static_assert(sizeof(ag_fn) == 16u, \"ag_fn layout\");\n");
    buf_str(b, "_Static_assert(AEGIR_RT_ABI_VERSION == 7u, \"runtime ABI\");\n");
    /* Typed slot-buffer element wrappers. The wrapper struct gives the slot
     * memory a type distinct from RtBuf and the union temporaries, so strict
     * aliasing lets the C compiler keep RtBuf->slots/cap cached across loops
     * instead of treating every slot access as a possible alias of them. */
    buf_str(b, "typedef struct ag_slot_bool { bool v; } ag_slot_bool;\n"
               "typedef struct ag_slot_i32 { int32_t v; } ag_slot_i32;\n"
               "typedef struct ag_slot_i64 { int64_t v; } ag_slot_i64;\n"
               "typedef struct ag_slot_u32 { uint32_t v; } ag_slot_u32;\n"
               "typedef struct ag_slot_u64 { uint64_t v; } ag_slot_u64;\n"
               "typedef struct ag_slot_f32 { float v; } ag_slot_f32;\n"
               "typedef struct ag_slot_f64 { double v; } ag_slot_f64;\n"
               "typedef struct ag_slot_str { ag_str v; } ag_slot_str;\n");
    if (module_uses_slot_get_opt(mod)) {
        /* Empty-buffer sentinel for slot_get_opt's NULL handle path. */
        buf_str(b, "static const RtBuf ag_buf_zero = { NULL, 0u };\n");
    }
    buf_str(b, "\n");

    /* String table data. */
    for (i = 0; i < mod->nstrings; i++) {
        const BcString *s = &mod->strings[i];
        uint32_t j;
        buf_fmt(b, "static const uint8_t ag_strtab_%u[%u] = {", (unsigned)i,
                (unsigned)(s->len == 0 ? 1u : s->len));
        if (s->len == 0) {
            buf_str(b, "0");
        } else {
            for (j = 0; j < s->len; j++) {
                buf_fmt(b, "%s0x%02X", j == 0 ? "" : ", ",
                        (unsigned)s->data[j]);
            }
        }
        buf_str(b, "};\n");
    }
    if (mod->nstrings > 0) {
        buf_str(b, "\n");
    }

    /* Array typedefs first: struct/enum fields may contain array types whose
     * TypeIds were created after the containing aggregate. */
    for (i = AEGIR_BUILTIN_TYPE_COUNT; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        TypeLayout tl;
        if (td->kind != (uint32_t)TY_ARRAY) {
            continue;
        }
        if (!layout_type(mod, (TypeId)i, &tl)) {
            *err = "invalid type layout";
            return false;
        }
        buf_str(b, "typedef struct ag_ty_");
        buf_fmt(b, "%u { ", (unsigned)i);
        emit_value_type(b, mod, td->base);
        buf_fmt(b, " d[%u]; } ag_ty_%u;\n", (unsigned)td->array_len,
                (unsigned)i);
        buf_fmt(b, "_Static_assert(sizeof(ag_ty_%u) == %uu, \"array layout\");\n",
                (unsigned)i, (unsigned)tl.size);
    }
    /* Forward pointer typedefs for recursive aggregate values (boxed). */
    {
        uint8_t *type_state;
        uint32_t ti;
        type_state = (uint8_t *)calloc(
            mod->ntypes == 0 ? 1u : (size_t)mod->ntypes, sizeof(uint8_t));
        if (type_state == NULL) {
            *err = "out of memory emitting aggregate types";
            return false;
        }
        for (ti = AEGIR_BUILTIN_TYPE_COUNT; ti < mod->ntypes; ti++) {
            const BcTypeDef *td = &mod->types[ti];
            if ((td->kind == (uint32_t)TY_STRUCT ||
                 td->kind == (uint32_t)TY_ENUM) &&
                layout_type_is_recursive(mod, (TypeId)ti)) {
                buf_fmt(b, "typedef struct ag_ty_%u *ag_ty_%u;\n",
                        (unsigned)ti, (unsigned)ti);
            }
        }
        for (ti = AEGIR_BUILTIN_TYPE_COUNT; ti < mod->ntypes; ti++) {
            const BcTypeDef *td = &mod->types[ti];
            if (td->kind != (uint32_t)TY_STRUCT &&
                td->kind != (uint32_t)TY_ENUM) {
                continue;
            }
            if (!emit_type_def(b, mod, (TypeId)ti, type_state, err)) {
                free(type_state);
                return false;
            }
        }
        free(type_state);
    }
    buf_str(b, "\n");

    if (!emit_c_ffi_decls(b, mod, NULL, err)) {
        return false;
    }

    /* Mutable module globals. Scalar bool/integer/float cells use
     * sequentially consistent atomic operations; other values copy through
     * the runtime global lock. */
    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeKind gk = (TypeKind)mod->types[g->type].kind;
        if (split && !define_globals) {
            buf_str(b, "extern ");
            emit_value_type(b, mod, g->type);
            buf_fmt(b, " ag_g_%u;\n", (unsigned)i);
            continue;
        }
        if (!split) {
            buf_str(b, "static ");
        }
        if ((g->flags & BC_GLOBAL_TLS) != 0) {
            buf_str(b, "AEGIR_RT_THREAD_LOCAL ");
        }
        emit_value_type(b, mod, g->type);
        buf_fmt(b, " ag_g_%u", (unsigned)i);
        if ((g->flags & BC_GLOBAL_STATIC) != 0) {
            buf_str(b, " = ");
            if (gk == TY_BOOL) {
                buf_str(b, g->init_bits != 0 ? "true" : "false");
            } else if (gk == TY_I32) {
                int32_t v = (int32_t)(uint32_t)g->init_bits;
                if (v == INT32_MIN) {
                    buf_str(b, "INT32_MIN");
                } else {
                    buf_fmt(b, "%ld", (long)v);
                }
            } else if (gk == TY_I64) {
                int64_t v = bits_to_i64(g->init_bits);
                if (v == INT64_MIN) {
                    buf_str(b, "INT64_MIN");
                } else if (v < 0) {
                    buf_fmt(b, "((int64_t)-%lldLL)", (long long)(-v));
                } else {
                    buf_fmt(b, "INT64_C(%lld)", (long long)v);
                }
            } else if (gk == TY_U32) {
                buf_fmt(b, "UINT32_C(%u)", (unsigned)(uint32_t)g->init_bits);
            } else {
                buf_fmt(b, "UINT64_C(%llu)",
                        (unsigned long long)g->init_bits);
            }
        }
        buf_str(b, ";\n");
    }
    if (mod->nglobals > 0) {
        buf_str(b, "\n");
    }

    /* Stack union. */
    buf_str(b, "typedef union ag_val {\n"
               "    bool b;\n"
               "    int32_t i32;\n"
               "    int64_t i64;\n"
               "    uint32_t u32;\n"
               "    uint64_t u64;\n"
               "    float f32;\n"
               "    double f64;\n"
               "    ag_str str;\n"
               "    ag_slice slice;\n"
               "    void *ptr;\n");
    if (has_fn) {
        buf_str(b, "    ag_generic_fn fn;\n");
    }
    buf_str(b, "    RtChan *chan;\n"
               "    RtMutex *mutex;\n"
               "    RtAtomic *atomic;\n"
               "    RtThread *thread;\n"
               "    RtBuf *buf;\n"
               "    ag_fn c_fn;\n");
    for (i = AEGIR_BUILTIN_TYPE_COUNT; i < mod->ntypes; i++) {
        if (mod->types[i].kind == (uint32_t)TY_STRUCT ||
            mod->types[i].kind == (uint32_t)TY_ENUM ||
            mod->types[i].kind == (uint32_t)TY_ARRAY) {
            buf_fmt(b, "    ag_ty_%u a%u;\n", (unsigned)i, (unsigned)i);
        }
    }
    buf_str(b, "} ag_val;\n\n");

    /* Extern C prototypes. */
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        if ((fn->flags & BC_FUNC_EXTERN) == 0) {
            continue;
        }
        buf_str(b, "extern ");
        if (!emit_c_abi_type(b, mod, NULL, fn->ret_type, err)) {
            return false;
        }
        buf_fmt(b, " %.*s(", (int)fn->name_len, (const char *)fn->name);
        if (!emit_c_abi_param_list(b, mod, NULL, fn, "ag_p", err)) {
            return false;
        }
        buf_str(b, ");\n");
    }
    buf_str(b, "\n");

    /* Forward declarations of defined functions. */
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        if (split && !c_defined_here(mod, opts, i)) {
            buf_str(b, "extern ");
        } else if (!split) {
            buf_str(b, "static ");
        }
        emit_value_type(b, mod, fn->ret_type);
        buf_str(b, " ");
        emit_fn_name(b, fn, i);
        buf_str(b, "(");
        if (fn->nparams == 0) {
            buf_str(b, "void");
        } else {
            for (j = 0; j < fn->nparams; j++) {
                if (j > 0) {
                    buf_str(b, ", ");
                }
                emit_param_type(b, mod, fn->local_types[j]);
                buf_fmt(b, " ag_l%u", (unsigned)j);
            }
        }
        buf_str(b, ");\n");
    }
    buf_str(b, "\n");

    if (!emit_closure_support(b, mod, err)) {
        return false;
    }

    /* Mark spawn targets. */
    spawn_used = (bool *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                                sizeof(bool));
    if (spawn_used == NULL) {
        *err = "out of memory emitting C";
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            if ((BcOp)fn->code[pc].op == BC_SPAWN &&
                fn->code[pc].operand < mod->nfuncs) {
                spawn_used[fn->code[pc].operand] = true;
            }
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if (!spawn_used[i]) {
            continue;
        }
        buf_fmt(b, "typedef struct ag_spawn_args_%u {\n", (unsigned)i);
        if (fn->nparams == 0) {
            buf_str(b, "    uint8_t d;\n");
        } else {
            for (j = 0; j < fn->nparams; j++) {
                buf_str(b, "    ");
                emit_param_type(b, mod, fn->local_types[j]);
                buf_fmt(b, " a%u;\n", (unsigned)j);
            }
        }
        buf_fmt(b, "} ag_spawn_args_%u;\n", (unsigned)i);
        if (split && !c_defined_here(mod, opts, i)) {
            buf_fmt(b, "void ag_spawn_trampoline_%u(void *vp);\n\n",
                    (unsigned)i);
            continue;
        }
        buf_fmt(b, "%svoid ag_spawn_trampoline_%u(void *vp) {\n",
                split ? "" : "static ", (unsigned)i);
        buf_fmt(b, "    ag_spawn_args_%u *ag_a = (ag_spawn_args_%u *)vp;\n",
                (unsigned)i, (unsigned)i);
        buf_str(b, "    ");
        emit_fn_name(b, fn, i);
        buf_str(b, "(");
        if (fn->nparams == 0) {
            buf_str(b, "");
        } else {
            for (j = 0; j < fn->nparams; j++) {
                buf_fmt(b, "%sag_a->a%u", j == 0 ? "" : ", ", (unsigned)j);
            }
        }
        buf_str(b, ");\n");
        buf_str(b, "    rt_free(ag_a);\n");
        buf_str(b, "}\n\n");
    }
    free(spawn_used);
    spawn_used = NULL;

    if (!emit_cb_invoke_helpers(b, mod, err)) {
        return false;
    }
    if (!emit_cb_trampolines(b, mod, err)) {
        return false;
    }

    /* Function bodies. */
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        FnAnalysis an;
        uint32_t j;
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        if (split && !c_defined_here(mod, opts, i)) {
            continue;
        }
        if (!analyze_function(mod, fn, &an, err)) {
            return false;
        }
        if (!split) {
            buf_str(b, "static ");
        }
        emit_value_type(b, mod, fn->ret_type);
        buf_str(b, " ");
        emit_fn_name(b, fn, i);
        buf_str(b, "(");
        if (fn->nparams == 0) {
            buf_str(b, "void");
        } else {
            for (j = 0; j < fn->nparams; j++) {
                if (j > 0) {
                    buf_str(b, ", ");
                }
                emit_param_type(b, mod, fn->local_types[j]);
                buf_fmt(b, " ag_l%u", (unsigned)j);
            }
        }
        buf_str(b, ") {\n");
        if (track_frames) {
            buf_str(b, "    rt_frame_enter(\"");
            buf_bytes(b, fn->name, fn->name_len);
            buf_str(b, "\", ");
            buf_c_path(b, source_path);
            buf_str(b, ");\n");
        }
        for (j = 0; j < fn->nparams; j++) {
            buf_fmt(b, "    (void)ag_l%u;\n", (unsigned)j);
        }
        buf_fmt(b, "    ag_val ag_s[%u] = {0};\n",
                (unsigned)(an.max_depth == 0 ? 1u : an.max_depth));
        buf_str(b, "    (void)ag_s;\n");
        for (j = fn->nparams; j < fn->local_count; j++) {
            buf_str(b, "    ");
            emit_value_type(b, mod, fn->local_types[j]);
            buf_fmt(b, " ag_l%u = {0};\n", (unsigned)j);
            buf_fmt(b, "    (void)ag_l%u;\n", (unsigned)j);
        }
        {
        uint32_t last_line = 0;
        for (pc = 0; pc < fn->code_len; pc++) {
            BcInstr ins;
            BcOp op;
            int32_t d;
            if (!an.reachable[pc]) {
                continue;
            }
            ins = fn->code[pc];
            op = (BcOp)ins.op;
            if (ins.line != 0u && ins.line != last_line) {
                buf_fmt(b, "#line %u ", (unsigned)ins.line);
                buf_c_path(b, source_path);
                buf_str(b, "\n");
                last_line = ins.line;
            }
            if (an.edge_target[pc]) {
                buf_fmt(b, "L%u: ;\n", (unsigned)pc);
            }
            if (track_frames && ins.line != 0u && instr_may_trap(&ins)) {
                buf_fmt(b, "    rt_set_loc(%u, %u);\n", (unsigned)ins.line,
                        (unsigned)ins.col);
            }
            d = an.depth[pc];
            switch (op) {
            case BC_NOP:
                break;
            case BC_PUSH_I32:
                buf_fmt(b, "    ag_s[%d].i32 = rt_bits_i32(0x%08" PRIX32 "U);\n",
                        d, (uint32_t)ins.imm);
                break;
            case BC_PUSH_I64:
                buf_fmt(b, "    ag_s[%d].i64 = rt_bits_i64(UINT64_C(0x%016" PRIX64 "));\n",
                        d, bits_to_u64(ins.imm));
                break;
            case BC_PUSH_U32:
                buf_fmt(b, "    ag_s[%d].u32 = UINT32_C(0x%08" PRIX32 ");\n",
                        d, (uint32_t)ins.imm);
                break;
            case BC_PUSH_U64:
                buf_fmt(b, "    ag_s[%d].u64 = UINT64_C(0x%016" PRIX64 ");\n",
                        d, bits_to_u64(ins.imm));
                break;
            case BC_PUSH_F32:
                buf_fmt(b, "    ag_s[%d].f32 = rt_f32_from_bits(UINT32_C(0x%08" PRIX32 "));\n",
                        d, (uint32_t)ins.imm);
                break;
            case BC_PUSH_F64:
                buf_fmt(b, "    ag_s[%d].f64 = rt_f64_from_bits(UINT64_C(0x%016" PRIX64 "));\n",
                        d, bits_to_u64(ins.imm));
                break;
            case BC_PUSH_BOOL:
                buf_fmt(b, "    ag_s[%d].b = %s;\n", d,
                        ins.imm != 0 ? "true" : "false");
                break;
            case BC_PUSH_STR:
                buf_fmt(b, "    ag_s[%d].str.ptr = ag_strtab_%u;\n", d,
                        (unsigned)ins.operand);
                buf_fmt(b, "    ag_s[%d].str.len = UINT32_C(%u);\n", d,
                        (unsigned)mod->strings[ins.operand].len);
                break;
            case BC_LOAD: {
                BcInstr fused;
                SimpleArrayIndex sidx;
                TypeId lt = fn->local_types[ins.operand];
                if (!track_frames && ins.operand < fn->local_count &&
                    (size_t)lt < (size_t)mod->ntypes &&
                    mod->types[lt].kind == (uint32_t)TY_ARRAY &&
                    match_simple_array_index(fn, &an, pc + 1u, d + 1, &sidx)) {
                    uint32_t get_pc = pc + 1u + sidx.nins;
                    if (get_pc < fn->code_len &&
                        an.reachable[get_pc] && !an.edge_target[get_pc] &&
                        an.depth[get_pc] == (int32_t)(d + 2) &&
                        (fn->code[get_pc].op == (uint8_t)BC_ARRAY_GET ||
                         fn->code[get_pc].op == (uint8_t)BC_ARRAY_GET_NC) &&
                        (TypeId)fn->code[get_pc].operand == lt &&
                        emit_fused_array_get(
                            b, mod, fn, &an, &fn->code[get_pc], lt,
                            ARR_ELEM_LOCAL, ins.operand, 0u, 0u, 0u, &sidx,
                            d, source_path, &last_line)) {
                        pc = get_pc;
                        break;
                    }
                }
                if (agg_type_is_aggregate(mod, lt) &&
                    agg_fuse_next(mod, fn, &an, pc, lt, (uint32_t)d,
                                  &fused)) {
                    if (!emit_fused_agg_access(b, mod, lt, &fused, false, 0u,
                                               ins.operand, (uint32_t)d)) {
                        analysis_free(&an);
                        *err = "invalid fused aggregate load";
                        return false;
                    }
                    pc++;
                    break;
                }
                buf_fmt(b, "    ");
                emit_slot(b, (uint32_t)d, mod, lt);
                buf_fmt(b, " = ag_l%u;\n", (unsigned)ins.operand);
                break;
            }
            case BC_STORE:
                buf_fmt(b, "    ag_l%u = ", (unsigned)ins.operand);
                emit_slot(b, (uint32_t)(d - 1), mod,
                          fn->local_types[ins.operand]);
                buf_str(b, ";\n");
                break;
            case BC_GLOBAL_LOAD: {
                const BcGlobal *g = &mod->globals[ins.operand];
                TypeKind gk = (TypeKind)mod->types[g->type].kind;
                if ((g->flags & BC_GLOBAL_TLS) != 0) {
                    buf_str(b, "    ");
                    emit_slot(b, (uint32_t)d, mod, g->type);
                    buf_fmt(b, " = ag_g_%u;\n", (unsigned)ins.operand);
                    break;
                }
                if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
                    buf_str(b, "    ");
                    emit_slot(b, (uint32_t)d, mod, g->type);
                    if (gk == TY_F32) {
                        buf_fmt(b, " = rt_atomic_load_f32(&ag_g_%u);\n",
                                (unsigned)ins.operand);
                    } else if (gk == TY_F64) {
                        buf_fmt(b, " = rt_atomic_load_f64(&ag_g_%u);\n",
                                (unsigned)ins.operand);
                    } else {
                        buf_fmt(b, " = __atomic_load_n(&ag_g_%u, __ATOMIC_SEQ_CST);\n",
                                (unsigned)ins.operand);
                    }
                } else {
                    buf_str(b, "    rt_global_lock(); ");
                    emit_slot(b, (uint32_t)d, mod, g->type);
                    buf_fmt(b, " = ag_g_%u; rt_global_unlock();\n",
                            (unsigned)ins.operand);
                }
                break;
            }
            case BC_GLOBAL_STORE: {
                const BcGlobal *g = &mod->globals[ins.operand];
                TypeKind gk = (TypeKind)mod->types[g->type].kind;
                if ((g->flags & BC_GLOBAL_TLS) != 0) {
                    buf_fmt(b, "    ag_g_%u = ", (unsigned)ins.operand);
                    emit_slot(b, (uint32_t)(d - 1), mod, g->type);
                    buf_str(b, ";\n");
                    break;
                }
                if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
                    if (gk == TY_F32) {
                        buf_fmt(b, "    rt_atomic_store_f32(&ag_g_%u, ag_s[%d].f32);\n",
                                (unsigned)ins.operand, d - 1);
                    } else if (gk == TY_F64) {
                        buf_fmt(b, "    rt_atomic_store_f64(&ag_g_%u, ag_s[%d].f64);\n",
                                (unsigned)ins.operand, d - 1);
                    } else {
                        buf_fmt(b, "    __atomic_store_n(&ag_g_%u, ",
                                (unsigned)ins.operand);
                        emit_slot(b, (uint32_t)(d - 1), mod, g->type);
                        buf_str(b, ", __ATOMIC_SEQ_CST);\n");
                    }
                } else {
                    buf_str(b, "    rt_global_lock(); ag_g_");
                    buf_fmt(b, "%u = ", (unsigned)ins.operand);
                    emit_slot(b, (uint32_t)(d - 1), mod, g->type);
                    buf_str(b, "; rt_global_unlock();\n");
                }
                break;
            }
            case BC_MAKE_GLOBAL_REF: {
                TypeId ref_ty = find_ref_type(
                    mod, mod->globals[ins.operand].type, ins.imm != 0);
                if (ref_ty == TID_INVALID) {
                    analysis_free(&an);
                    *err = "missing global reference type";
                    return false;
                }
                buf_str(b, "    ");
                emit_slot(b, (uint32_t)d, mod, ref_ty);
                buf_fmt(b, " = (void *)&ag_g_%u;\n", (unsigned)ins.operand);
                break;
            }
            case BC_POP:
                break;
            case BC_NEG_I32:
                if ((ins.operand & BC_OPF_NOCHECK) != 0) {
                    buf_fmt(b, "    ag_s[%d].i32 = (int32_t)(0u - (uint32_t)ag_s[%d].i32);\n",
                            d - 1, d - 1);
                } else {
                    buf_fmt(b, "    ag_s[%d].i32 = rt_neg_i32(ag_s[%d].i32);\n",
                            d - 1, d - 1);
                }
                break;
            case BC_NEG_I64:
                if ((ins.operand & BC_OPF_NOCHECK) != 0) {
                    buf_fmt(b, "    ag_s[%d].i64 = (int64_t)(0ULL - (uint64_t)ag_s[%d].i64);\n",
                            d - 1, d - 1);
                } else {
                    buf_fmt(b, "    ag_s[%d].i64 = rt_neg_i64(ag_s[%d].i64);\n",
                            d - 1, d - 1);
                }
                break;
            case BC_NEG_F32:
                buf_fmt(b, "    ag_s[%d].f32 = rt_neg_f32(ag_s[%d].f32);\n",
                        d - 1, d - 1);
                break;
            case BC_NEG_F64:
                buf_fmt(b, "    ag_s[%d].f64 = rt_neg_f64(ag_s[%d].f64);\n",
                        d - 1, d - 1);
                break;
            case BC_NOT_BOOL:
                buf_fmt(b, "    ag_s[%d].b = !ag_s[%d].b;\n", d - 1, d - 1);
                break;
            case BC_BITNOT_I32:
                buf_fmt(b, "    ag_s[%d].i32 = (int32_t)(~(uint32_t)ag_s[%d].i32);\n",
                        d - 1, d - 1);
                break;
            case BC_BITNOT_I64:
                buf_fmt(b, "    ag_s[%d].i64 = (int64_t)(~(uint64_t)ag_s[%d].i64);\n",
                        d - 1, d - 1);
                break;
            case BC_BITNOT_U32:
                buf_fmt(b, "    ag_s[%d].u32 = ~ag_s[%d].u32;\n", d - 1, d - 1);
                break;
            case BC_BITNOT_U64:
                buf_fmt(b, "    ag_s[%d].u64 = ~ag_s[%d].u64;\n", d - 1, d - 1);
                break;
            case BC_EQ_BOOL:
            case BC_NE_BOOL:
                buf_fmt(b, "    ag_s[%d].b = (ag_s[%d].b %s ag_s[%d].b);\n",
                        d - 2, d - 2, op == BC_EQ_BOOL ? "==" : "!=",
                        d - 1);
                break;
            case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32:
            case BC_DIV_F32: {
                const char *helper = op == BC_ADD_F32 ? "rt_add_f32" :
                                     op == BC_SUB_F32 ? "rt_sub_f32" :
                                     op == BC_MUL_F32 ? "rt_mul_f32" :
                                                        "rt_div_f32";
                buf_fmt(b, "    ag_s[%d].f32 = %s(ag_s[%d].f32, ag_s[%d].f32);\n",
                        d - 2, helper, d - 2, d - 1);
                break;
            }
            case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64:
            case BC_DIV_F64: {
                const char *helper = op == BC_ADD_F64 ? "rt_add_f64" :
                                     op == BC_SUB_F64 ? "rt_sub_f64" :
                                     op == BC_MUL_F64 ? "rt_mul_f64" :
                                                        "rt_div_f64";
                buf_fmt(b, "    ag_s[%d].f64 = %s(ag_s[%d].f64, ag_s[%d].f64);\n",
                        d - 2, helper, d - 2, d - 1);
                break;
            }
            case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32:
            case BC_LE_F32: case BC_GT_F32: case BC_GE_F32:
            case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64:
            case BC_LE_F64: case BC_GT_F64: case BC_GE_F64: {
                bool is32 = op == BC_EQ_F32 || op == BC_NE_F32 ||
                            op == BC_LT_F32 || op == BC_LE_F32 ||
                            op == BC_GT_F32 || op == BC_GE_F32;
                const char *f = is32 ? "f32" : "f64";
                const char *cop;
                switch (op) {
                case BC_EQ_F32: case BC_EQ_F64: cop = "=="; break;
                case BC_NE_F32: case BC_NE_F64: cop = "!="; break;
                case BC_LT_F32: case BC_LT_F64: cop = "<"; break;
                case BC_LE_F32: case BC_LE_F64: cop = "<="; break;
                case BC_GT_F32: case BC_GT_F64: cop = ">"; break;
                default: cop = ">="; break;
                }
                buf_fmt(b, "    ag_s[%d].b = (ag_s[%d].%s %s ag_s[%d].%s);\n",
                        d - 2, d - 2, f, cop, d - 1, f);
                break;
            }
            case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
            case BC_DIV_I32: case BC_MOD_I32:
            case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
            case BC_DIV_I64: case BC_MOD_I64:
            case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
            case BC_DIV_U32: case BC_MOD_U32:
            case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
            case BC_DIV_U64: case BC_MOD_U64:
            case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32:
            case BC_LE_I32: case BC_GT_I32: case BC_GE_I32:
            case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64:
            case BC_LE_I64: case BC_GT_I64: case BC_GE_I64:
            case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32:
            case BC_LE_U32: case BC_GT_U32: case BC_GE_U32:
            case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64:
            case BC_LE_U64: case BC_GT_U64: case BC_GE_U64: {
                TypeId bt;
                bool is_cmp;
                (void)binary_type(op, &bt, &is_cmp);
                if (is_cmp) {
                    const char *f = (bt == TID_I32) ? "i32" :
                                    (bt == TID_I64) ? "i64" :
                                    (bt == TID_U32) ? "u32" : "u64";
                    const char *cmpo;
                    bool is_signed = (bt == TID_I32 || bt == TID_I64);
                    switch (op) {
                    case BC_EQ_I32: case BC_EQ_I64:
                    case BC_EQ_U32: case BC_EQ_U64: cmpo = "=="; break;
                    case BC_NE_I32: case BC_NE_I64:
                    case BC_NE_U32: case BC_NE_U64: cmpo = "!="; break;
                    case BC_LT_I32: case BC_LT_I64:
                    case BC_LT_U32: case BC_LT_U64: cmpo = "<"; break;
                    case BC_LE_I32: case BC_LE_I64:
                    case BC_LE_U32: case BC_LE_U64: cmpo = "<="; break;
                    case BC_GT_I32: case BC_GT_I64:
                    case BC_GT_U32: case BC_GT_U64: cmpo = ">"; break;
                    default: cmpo = ">="; break;
                    }
                    (void)is_signed;
                    buf_fmt(b, "    ag_s[%d].b = (ag_s[%d].%s %s ag_s[%d].%s);\n",
                            d - 2, d - 2, f, cmpo, d - 1, f);
                } else {
                    const char *f = (bt == TID_I32) ? "i32" :
                                    (bt == TID_I64) ? "i64" :
                                    (bt == TID_U32) ? "u32" : "u64";
                    const char *helper = NULL;
                    switch (op) {
                    case BC_ADD_I32: case BC_ADD_I64:
                    case BC_ADD_U32: case BC_ADD_U64: helper = "add"; break;
                    case BC_SUB_I32: case BC_SUB_I64:
                    case BC_SUB_U32: case BC_SUB_U64: helper = "sub"; break;
                    case BC_MUL_I32: case BC_MUL_I64:
                    case BC_MUL_U32: case BC_MUL_U64: helper = "mul"; break;
                    case BC_DIV_I32: case BC_DIV_I64:
                    case BC_DIV_U32: case BC_DIV_U64: helper = "div"; break;
                    case BC_MOD_I32: case BC_MOD_I64:
                    case BC_MOD_U32: case BC_MOD_U64: helper = "mod"; break;
                    default: break;
                    }
                    if (helper == NULL) {
                        analysis_free(&an);
                        *err = "internal arithmetic opcode mapping";
                        return false;
                    }
                    {
                        bool nocheck = (ins.operand & BC_OPF_NOCHECK) != 0;
                        bool is_divmod = strcmp(helper, "div") == 0 ||
                                         strcmp(helper, "mod") == 0;
                        const char *cop = strcmp(helper, "add") == 0 ? "+" :
                                          strcmp(helper, "sub") == 0 ? "-" : "*";
                        if (nocheck && is_divmod) {
                            buf_fmt(b, "    ag_s[%d].%s = ag_s[%d].%s %s ag_s[%d].%s;\n",
                                    d - 2, f, d - 2, f,
                                    strcmp(helper, "div") == 0 ? "/" : "%",
                                    d - 1, f);
                        } else if (nocheck && bt == TID_I32) {
                            buf_fmt(b, "    ag_s[%d].i32 = (int32_t)((uint32_t)ag_s[%d].i32 %s (uint32_t)ag_s[%d].i32);\n",
                                    d - 2, d - 2, cop, d - 1);
                        } else if (nocheck && bt == TID_I64) {
                            buf_fmt(b, "    ag_s[%d].i64 = (int64_t)((uint64_t)ag_s[%d].i64 %s (uint64_t)ag_s[%d].i64);\n",
                                    d - 2, d - 2, cop, d - 1);
                        } else if (bt == TID_I32 || bt == TID_I64 ||
                                   is_divmod) {
                            buf_fmt(b, "    ag_s[%d].%s = rt_%s_%s(ag_s[%d].%s, ag_s[%d].%s);\n",
                                    d - 2, f, helper, f, d - 2, f, d - 1, f);
                        } else {
                            buf_fmt(b, "    ag_s[%d].%s = (%s)(ag_s[%d].%s %s ag_s[%d].%s);\n",
                                    d - 2, f,
                                    bt == TID_U32 ? "uint32_t" : "uint64_t",
                                    d - 2, f, cop, d - 1, f);
                        }
                    }
                }
                break;
            }
            case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
            case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
            case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
            case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64: {
                TypeId bt;
                bool is_cmp;
                const char *cop;
                (void)binary_type(op, &bt, &is_cmp);
                switch (op) {
                case BC_AND_I32: case BC_AND_I64:
                case BC_AND_U32: case BC_AND_U64: cop = "&"; break;
                case BC_OR_I32: case BC_OR_I64:
                case BC_OR_U32: case BC_OR_U64: cop = "|"; break;
                default: cop = "^"; break;
                }
                if (bt == TID_I32) {
                    buf_fmt(b, "    ag_s[%d].i32 = (int32_t)((uint32_t)ag_s[%d].i32 %s (uint32_t)ag_s[%d].i32);\n",
                            d - 2, d - 2, cop, d - 1);
                } else if (bt == TID_I64) {
                    buf_fmt(b, "    ag_s[%d].i64 = (int64_t)((uint64_t)ag_s[%d].i64 %s (uint64_t)ag_s[%d].i64);\n",
                            d - 2, d - 2, cop, d - 1);
                } else {
                    const char *f = (bt == TID_U32) ? "u32" : "u64";
                    buf_fmt(b, "    ag_s[%d].%s = ag_s[%d].%s %s ag_s[%d].%s;\n",
                            d - 2, f, d - 2, f, cop, d - 1, f);
                }
                break;
            }
            case BC_SHL_I32: case BC_SHL_I64:
            case BC_SHL_U32: case BC_SHL_U64:
            case BC_SHR_I32: case BC_SHR_I64:
            case BC_SHR_U32: case BC_SHR_U64: {
                TypeId bt;
                bool is_cmp;
                const char *f;
                const char *helper;
                (void)binary_type(op, &bt, &is_cmp);
                f = (bt == TID_I32) ? "i32" : (bt == TID_I64) ? "i64" :
                    (bt == TID_U32) ? "u32" : "u64";
                switch (op) {
                case BC_SHL_I32: helper = "rt_shl_i32"; break;
                case BC_SHL_I64: helper = "rt_shl_i64"; break;
                case BC_SHL_U32: helper = "rt_shl_u32"; break;
                case BC_SHL_U64: helper = "rt_shl_u64"; break;
                case BC_SHR_I32: helper = "rt_shr_i32"; break;
                case BC_SHR_I64: helper = "rt_shr_i64"; break;
                case BC_SHR_U32: helper = "rt_shr_u32"; break;
                default: helper = "rt_shr_u64"; break;
                }
                buf_fmt(b, "    ag_s[%d].%s = %s(ag_s[%d].%s, ag_s[%d].%s);\n",
                        d - 2, f, helper, d - 2, f, d - 1, f);
                break;
            }
            case BC_JMP:
                buf_fmt(b, "    goto L%u;\n", (unsigned)ins.operand);
                break;
            case BC_JMP_IF_FALSE:
                buf_fmt(b, "    if (!ag_s[%d].b) goto L%u;\n", d - 1,
                        (unsigned)ins.operand);
                break;
            case BC_JMP_IF_TRUE:
                buf_fmt(b, "    if (ag_s[%d].b) goto L%u;\n", d - 1,
                        (unsigned)ins.operand);
                break;
            case BC_CALL: {
                const BcFunction *callee = &mod->funcs[ins.operand];
                uint32_t k;
                uint32_t base = (uint32_t)(d - (int32_t)callee->nparams);
                bool callee_extern = (callee->flags & BC_FUNC_EXTERN) != 0;
                if (callee_extern) {
                    if (callee->ret_type != TID_VOID) {
                        if (type_is_c_ptr_like(mod, callee->ret_type)) {
                            buf_fmt(b, "    ag_s[%u].ptr = (void *)(uintptr_t)",
                                    base);
                        } else if (type_is_c_fn_ptr(mod,
                                                    callee->ret_type)) {
                            buf_fmt(b, "    ag_s[%u].fn = (ag_generic_fn)",
                                    base);
                        } else {
                            buf_str(b, "    ");
                            emit_slot(b, base, mod, callee->ret_type);
                            buf_str(b, " = ");
                        }
                    } else {
                        buf_str(b, "    ");
                    }
                    buf_bytes(b, callee->name, callee->name_len);
                    buf_str(b, "(");
                    for (k = 0; k < callee->nparams; k++) {
                        TypeId pt = callee->local_types[k];
                        if (k > 0) {
                            buf_str(b, ", ");
                        }
                        if (!emit_slot_as_c_abi_arg(b, mod, pt, base + k,
                                                    err)) {
                            analysis_free(&an);
                            return false;
                        }
                    }
                    buf_str(b, ");\n");
                    break;
                }
                buf_str(b, "    ");
                if (callee->ret_type != TID_VOID) {
                    emit_slot(b, base, mod, callee->ret_type);
                    buf_str(b, " = ");
                }
                emit_fn_name(b, callee, ins.operand);
                buf_str(b, "(");
                for (k = 0; k < callee->nparams; k++) {
                    TypeId pt = callee->local_types[k];
                    if (k > 0) {
                        buf_str(b, ", ");
                    }
                    if (is_ref_kind(mod, pt)) {
                        buf_str(b, "(");
                        emit_base_type(b, mod, mod->types[pt].base);
                        buf_str(b, " *)");
                        emit_slot(b, base + k, mod, pt);
                    } else {
                        emit_slot(b, base + k, mod, pt);
                    }
                }
                buf_str(b, ");\n");
                break;
            }
            case BC_PUSH_FN:
                buf_fmt(b, "    ag_s[%d].fn = (ag_generic_fn)&"
                           "ag_cb_trampoline_%u;\n",
                        d, (unsigned)ins.operand);
                break;
            case BC_CALL_INDIRECT: {
                const BcTypeDef *ftd = &mod->types[ins.operand];
                uint32_t nargs = (uint32_t)ins.imm;
                uint32_t base = (uint32_t)(d - (int32_t)nargs - 1);
                uint32_t k;
                if (ftd->base == (TypeId)TID_VOID) {
                    buf_fmt(b, "    ag_fninvoke_%u(ag_s[%u].fn",
                            (unsigned)ins.operand, base);
                    for (k = 0; k < nargs; k++) {
                        buf_str(b, ", ");
                        emit_slot(b, base + 1u + k, mod,
                                  ftd->field_types[k]);
                    }
                    buf_str(b, ");\n");
                } else {
                    buf_str(b, "    { ");
                    emit_value_type(b, mod, ftd->base);
                    buf_fmt(b, " ag_r = ag_fninvoke_%u(ag_s[%u].fn",
                            (unsigned)ins.operand, base);
                    for (k = 0; k < nargs; k++) {
                        buf_str(b, ", ");
                        emit_slot(b, base + 1u + k, mod,
                                  ftd->field_types[k]);
                    }
                    buf_str(b, "); ");
                    emit_slot(b, base, mod, ftd->base);
                    buf_str(b, " = ag_r; }\n");
                }
                break;
            }
            case BC_CALL_BUILTIN: {
                uint32_t np = 0;
                TypeId rty = TID_VOID;
                uint32_t base;
                TypeId h;
                TypeId t;
                uint32_t aux;
                if (!bc_builtin_shape(mod, ins.operand, ins.imm, &np, &rty)) {
                    analysis_free(&an);
                    *err = "invalid builtin shape in C emitter";
                    return false;
                }
                base = (uint32_t)(d - (int32_t)np);
                h = (TypeId)BC_BUILTIN_IMM_H(ins.imm);
                aux = BC_BUILTIN_IMM_AUX(ins.imm);
                t = bc_builtin_is_generic_shape(ins.operand) &&
                            ins.operand != (uint32_t)BI_ATOMIC_FENCE_ORD
                        ? bc_handle_payload(mod, h) : TID_INVALID;
                switch ((BuiltinId)ins.operand) {
                case BI_PRINT_I32:
                    buf_fmt(b, "    rt_print_i32(ag_s[%u].i32);\n", base);
                    break;
                case BI_PRINT_I64:
                    buf_fmt(b, "    rt_print_i64(ag_s[%u].i64);\n", base);
                    break;
                case BI_PRINT_U32:
                    buf_fmt(b, "    rt_print_u32(ag_s[%u].u32);\n", base);
                    break;
                case BI_PRINT_U64:
                    buf_fmt(b, "    rt_print_u64(ag_s[%u].u64);\n", base);
                    break;
                case BI_PRINT_F32:
                    buf_fmt(b, "    rt_print_f32(ag_s[%u].f32);\n", base);
                    break;
                case BI_PRINT_F64:
                    buf_fmt(b, "    rt_print_f64(ag_s[%u].f64);\n", base);
                    break;
                case BI_PRINT_STR:
                    buf_fmt(b, "    rt_print_str(ag_s[%u].str.ptr, ag_s[%u].str.len);\n",
                            base, base);
                    break;
                case BI_PRINT_BOOL:
                    buf_fmt(b, "    rt_print_bool(ag_s[%u].b);\n", base);
                    break;
                case BI_PRINT_NL:
                    buf_str(b, "    rt_print_nl();\n");
                    break;
                case BI_CHAN_CREATE: {
                    uint32_t esize = 0;
                    if (!emit_type_size(mod, t, &esize)) {
                        analysis_free(&an);
                        *err = "invalid channel payload layout";
                        return false;
                    }
                    buf_fmt(b, "    ag_s[%u].chan = rt_chan_create_typed(ag_s[%u].i32, %uu);\n",
                            base, base, (unsigned)esize);
                    break;
                }
                case BI_CHAN_SEND:
                case BI_CHAN_TRY_SEND: {
                    TypeId vt = stack_type_before(&an, pc, (uint32_t)d,
                                                  (int32_t)(base + 1u));
                    buf_fmt(b, "    ag_s[%u].b = %s(ag_s[%u].chan, ",
                            base,
                            ins.operand == (uint32_t)BI_CHAN_SEND
                                ? "rt_chan_send_bytes" : "rt_chan_try_send_bytes",
                            base);
                    emit_address_slot(b, base + 1u, mod, vt);
                    buf_str(b, ");\n");
                    break;
                }
                case BI_CHAN_RECV:
                case BI_CHAN_TRY_RECV:
                    buf_fmt(b, "    ag_s[%u].b = %s(ag_s[%u].chan, ag_s[%u].ptr);\n",
                            base,
                            ins.operand == (uint32_t)BI_CHAN_RECV
                                ? "rt_chan_recv_bytes" : "rt_chan_try_recv_bytes",
                            base, base + 1u);
                    break;
                case BI_CHAN_CLOSE:
                    buf_fmt(b, "    rt_chan_close(ag_s[%u].chan);\n", base);
                    break;
                case BI_CHAN_IS_CLOSED:
                    buf_fmt(b, "    ag_s[%u].b = rt_chan_is_closed(ag_s[%u].chan);\n",
                            base, base);
                    break;
                case BI_MUTEX_CREATE:
                    if (h == (uint32_t)TID_MUTEX) {
                        buf_fmt(b, "    ag_s[%u].mutex = rt_mutex_create();\n",
                                base);
                    } else {
                        uint32_t psize = 0;
                        if (!emit_type_size(mod, t, &psize)) {
                            analysis_free(&an);
                            *err = "invalid mutex payload layout";
                            return false;
                        }
                        buf_fmt(b, "    ag_s[%u].mutex = rt_mutex_create_payload(%uu, ",
                                base, (unsigned)psize);
                        emit_address_slot(b, base, mod, t);
                        buf_str(b, ");\n");
                    }
                    break;
                case BI_MUTEX_LOCK:
                    buf_fmt(b, "    rt_mutex_lock(ag_s[%u].mutex);\n", base);
                    break;
                case BI_MUTEX_UNLOCK:
                    buf_fmt(b, "    rt_mutex_unlock(ag_s[%u].mutex);\n", base);
                    break;
                case BI_MUTEX_GET:
                    buf_fmt(b, "    rt_mutex_get(ag_s[%u].mutex, ag_s[%u].ptr);\n",
                            base, base + 1u);
                    break;
                case BI_MUTEX_SWAP:
                    buf_fmt(b, "    rt_mutex_swap(ag_s[%u].mutex, ", base);
                    emit_address_slot(b, base + 1u, mod, t);
                    buf_str(b, ", ");
                    emit_address_slot(b, base, mod, t);
                    buf_str(b, ");\n");
                    break;
                case BI_ATOMIC_CREATE: {
                    unsigned width = emit_atomic_width(t);
                    if (width == 0u) {
                        analysis_free(&an);
                        *err = "invalid atomic payload type";
                        return false;
                    }
                    buf_str(b, "    { uint64_t ag_b = ");
                    emit_scalar_bits_expr(b, base, mod, t);
                    buf_fmt(b, ";\n      ag_s[%u].atomic = rt_atomic_create_typed(ag_b, %uu); }\n",
                            base, width);
                    break;
                }
                case BI_ATOMIC_LOAD:
                case BI_ATOMIC_LOAD_ORD: {
                    int order = ins.operand == (uint32_t)BI_ATOMIC_LOAD
                                    ? 4 : (int)aux;
                    unsigned aw = emit_atomic_width(t);
                    if (aw == 0u) {
                        analysis_free(&an);
                        *err = "invalid atomic payload type";
                        return false;
                    }
                    buf_fmt(b, "    { uint64_t ag_b = rt_atomic_load_inl(ag_s[%u].atomic, %d, %uu);\n",
                            base, order, aw);
                    emit_assign_bits(b, "ag_b", base, mod, t);
                    buf_str(b, "    }\n");
                    break;
                }
                case BI_ATOMIC_STORE:
                case BI_ATOMIC_STORE_ORD: {
                    int order = ins.operand == (uint32_t)BI_ATOMIC_STORE
                                    ? 4 : (int)aux;
                    unsigned aw = emit_atomic_width(t);
                    if (aw == 0u) {
                        analysis_free(&an);
                        *err = "invalid atomic payload type";
                        return false;
                    }
                    buf_str(b, "    { uint64_t ag_b = ");
                    emit_scalar_bits_expr(b, base + 1u, mod, t);
                    buf_fmt(b, ";\n      rt_atomic_store_inl(ag_s[%u].atomic, ag_b, %d, %uu); }\n",
                            base, order, aw);
                    break;
                }
                case BI_ATOMIC_ADD:
                case BI_ATOMIC_ADD_ORD: {
                    int order = ins.operand == (uint32_t)BI_ATOMIC_ADD
                                    ? 4 : (int)aux;
                    unsigned aw = emit_atomic_width(t);
                    if (aw == 0u) {
                        analysis_free(&an);
                        *err = "invalid atomic payload type";
                        return false;
                    }
                    buf_str(b, "    { uint64_t ag_b = ");
                    emit_scalar_bits_expr(b, base + 1u, mod, t);
                    buf_fmt(b, ";\n      uint64_t ag_r = rt_atomic_add_inl(ag_s[%u].atomic, ag_b, %d, %uu);\n",
                            base, order, aw);
                    emit_assign_bits(b, "ag_r", base, mod, t);
                    buf_str(b, "    }\n");
                    break;
                }
                case BI_ATOMIC_CAS:
                case BI_ATOMIC_CAS_ORD: {
                    int order = ins.operand == (uint32_t)BI_ATOMIC_CAS
                                    ? 4 : (int)aux;
                    unsigned aw = emit_atomic_width(t);
                    if (aw == 0u) {
                        analysis_free(&an);
                        *err = "invalid atomic payload type";
                        return false;
                    }
                    buf_str(b, "    { uint64_t ag_b = ");
                    emit_scalar_bits_expr(b, base + 1u, mod, t);
                    buf_str(b, "; uint64_t ag_d = ");
                    emit_scalar_bits_expr(b, base + 2u, mod, t);
                    buf_fmt(b, ";\n      uint64_t ag_r = rt_atomic_cas_inl(ag_s[%u].atomic, ag_b, ag_d, %d, %uu);\n",
                            base, order, aw);
                    emit_assign_bits(b, "ag_r", base, mod, t);
                    buf_str(b, "    }\n");
                    break;
                }
                case BI_ATOMIC_FENCE_ORD:
                    buf_fmt(b, "    rt_atomic_fence_ord(%d);\n", (int)aux);
                    break;
                case BI_ATOMIC_WAIT: {
                    buf_str(b, "    { uint64_t ag_b = ");
                    emit_scalar_bits_expr(b, base + 1u, mod, t);
                    buf_fmt(b, ";\n      bool ag_r = rt_atomic_wait(ag_s[%u].atomic, ag_b, ag_s[%u].i64);\n      ag_s[%u].b = ag_r; }\n",
                            base, base + 2u, base);
                    break;
                }
                case BI_ATOMIC_WAKE_ONE:
                    buf_fmt(b, "    rt_atomic_wake_one(ag_s[%u].atomic);\n",
                            base);
                    break;
                case BI_ATOMIC_WAKE_ALL:
                    buf_fmt(b, "    rt_atomic_wake_all(ag_s[%u].atomic);\n",
                            base);
                    break;
                case BI_JOIN:
                case BI_AWAIT:
                    buf_fmt(b, "    rt_thread_join(ag_s[%u].thread);\n", base);
                    break;
                case BI_DETACH:
                    buf_fmt(b, "    rt_thread_detach(ag_s[%u].thread);\n", base);
                    break;
                case BI_TASK_CANCEL:
                    buf_fmt(b, "    { bool ag_r = rt_task_cancel(*(RtThread **)ag_s[%u].ptr); ag_s[%u].b = ag_r; }\n",
                            base, base);
                    break;
                case BI_TASK_CANCELLED:
                    buf_fmt(b, "    ag_s[%u].b = rt_task_cancelled();\n", base);
                    break;
                case BI_TASK_SLEEP_MS:
                    buf_fmt(b, "    { bool ag_r = rt_task_sleep_ms(ag_s[%u].i64); ag_s[%u].b = ag_r; }\n",
                            base, base);
                    break;
                case BI_TASK_SET_WORKERS:
                    buf_fmt(b, "    rt_task_set_workers(ag_s[%u].i32);\n", base);
                    break;
                case BI_THREAD_YIELD:
                    buf_str(b, "    rt_thread_yield();\n");
                    break;
                case BI_CLOCK_NOW_MS:
                    buf_fmt(b, "    ag_s[%u].i64 = rt_clock_now_ms();\n", base);
                    break;
                case BI_TIMER_AFTER:
                    buf_fmt(b, "    ag_s[%u].i64 = rt_timer_after(ag_s[%u].i64);\n",
                            base, base);
                    break;
                case BI_TIMER_EXPIRED:
                    buf_fmt(b, "    ag_s[%u].b = rt_timer_expired(ag_s[%u].i64);\n",
                            base, base);
                    break;
                case BI_TIMER_REMAINING_MS:
                    buf_fmt(b, "    ag_s[%u].i64 = rt_timer_remaining_ms(ag_s[%u].i64);\n",
                            base, base);
                    break;
                case BI_TIMER_WAIT:
                    buf_fmt(b, "    ag_s[%u].b = rt_timer_wait(ag_s[%u].i64);\n",
                            base, base);
                    break;
                case BI_TASK_AWAIT_TIMEOUT:
                    buf_fmt(b, "    { bool ag_r = rt_task_await_timeout(*(RtThread **)ag_s[%u].ptr, ag_s[%u].i64); ag_s[%u].b = ag_r; }\n",
                            base, base + 1u, base);
                    break;
                case BI_RAW_ALLOC:
                    buf_fmt(b, "    ag_s[%u].ptr = rt_raw_alloc(ag_s[%u].i64);\n",
                            base, base);
                    break;
                case BI_RAW_FREE:
                    buf_fmt(b, "    rt_raw_free(ag_s[%u].ptr);\n", base);
                    break;
                case BI_PTR_ADDR:
                    buf_fmt(b, "    ag_s[%u].u64 = rt_ptr_addr(ag_s[%u].ptr);\n",
                            base, base);
                    break;
                case BI_PTR_FROM_ADDR:
                    buf_fmt(b, "    ag_s[%u].ptr = rt_ptr_from_addr(ag_s[%u].u64);\n",
                            base, base);
                    break;
                case BI_PTR_ATOMIC_LOAD:
                    buf_fmt(b, "    ag_s[%u].i64 = rt_ptr_atomic_load(ag_s[%u].ptr);\n",
                            base, base);
                    break;
                case BI_PTR_ATOMIC_STORE:
                    buf_fmt(b, "    rt_ptr_atomic_store(ag_s[%u].ptr, ag_s[%u].i64);\n",
                            base, base + 1u);
                    break;
                case BI_PTR_ATOMIC_CAS:
                    buf_fmt(b, "    ag_s[%u].i64 = rt_ptr_atomic_cas(ag_s[%u].ptr, ag_s[%u].i64, ag_s[%u].i64);\n",
                            base, base, base + 1u, base + 2u);
                    break;
                case BI_PTR_ATOMIC_ADD:
                    buf_fmt(b, "    ag_s[%u].i64 = rt_ptr_atomic_add(ag_s[%u].ptr, ag_s[%u].i64);\n",
                            base, base, base + 1u);
                    break;
                case BI_THREAD_ALLOC_SETUP:
                    buf_str(b, "    rt_thread_allocator_enable();\n");
                    break;
                case BI_THREAD_ALLOC_RESET:
                    buf_str(b, "    rt_thread_allocator_reset();\n");
                    break;
                case BI_THREAD_ALLOC_ACTIVE:
                    buf_fmt(b, "    ag_s[%u].b = rt_thread_allocator_active();\n",
                            base);
                    break;
                case BI_THREAD_ALLOC_COUNT:
                    buf_fmt(b, "    ag_s[%u].i64 = (int64_t)rt_thread_alloc_count();\n",
                            base);
                    break;
                case BI_THREAD_ALLOC_BYTES:
                    buf_fmt(b, "    ag_s[%u].i64 = (int64_t)rt_thread_alloc_bytes();\n",
                            base);
                    break;
                case BI_STR_LEN:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; ag_s[%u].i64 = rt_str_len_fast(ag_s0.ptr, ag_s0.len); }\n",
                            base, base);
                    break;
                case BI_STR_BYTE:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; int64_t ag_s1 = ag_s[%u].i64; ag_s[%u].i32 = rt_str_byte_fast(ag_s0.ptr, ag_s0.len, ag_s1); }\n",
                            base, base + 1u, base);
                    break;
                case BI_STR_SLICE:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; int64_t ag_s1 = ag_s[%u].i64; int64_t ag_s2 = ag_s[%u].i64; const uint8_t *ag_p = NULL; uint32_t ag_n = 0; rt_str_slice(ag_s0.ptr, ag_s0.len, ag_s1, ag_s2, &ag_p, &ag_n); ag_s[%u].str.ptr = ag_p; ag_s[%u].str.len = ag_n; }\n",
                            base, base + 1u, base + 2u, base, base);
                    break;
                case BI_STR_CONCAT:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; ag_str ag_s1 = ag_s[%u].str; const uint8_t *ag_p = NULL; uint32_t ag_n = 0; rt_str_concat(ag_s0.ptr, ag_s0.len, ag_s1.ptr, ag_s1.len, &ag_p, &ag_n); ag_s[%u].str.ptr = ag_p; ag_s[%u].str.len = ag_n; }\n",
                            base, base + 1u, base, base);
                    break;
                case BI_STR_EQ:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; ag_str ag_s1 = ag_s[%u].str; ag_s[%u].b = rt_str_eq(ag_s0.ptr, ag_s0.len, ag_s1.ptr, ag_s1.len); }\n",
                            base, base + 1u, base);
                    break;
                case BI_ASSERT:
                    buf_fmt(b, "    rt_assert(ag_s[%u].b);\n", base);
                    break;
                case BI_BUF_NEW:
                    buf_fmt(b, "    ag_s[%u].buf = rt_buf_new();\n", base);
                    break;
                case BI_BUF_RESERVE:
                    buf_fmt(b, "    rt_buf_reserve(ag_s[%u].buf, ag_s[%u].i64);\n",
                            base, base + 1u);
                    break;
                case BI_BUF_FREE:
                    buf_fmt(b, "    rt_buf_free(ag_s[%u].buf); ag_s[%u].buf = NULL;\n",
                            base, base);
                    break;
                case BI_SLOT_LOAD:
                case BI_SLOT_STORE:
                case BI_SLOT_GET_OPT:
                case BI_SLOT_TRY_PUSH:
                    analysis_free(&an);
                    *err = "slot intrinsics must be lowered to slot ops";
                    return false;
                case BI_EPRINT_STR:
                    buf_fmt(b, "    (void)rt_write_stderr(ag_s[%u].str.ptr, ag_s[%u].str.len);\n",
                            base, base);
                    break;
                case BI_EPRINT_NL:
                    buf_str(b, "    (void)rt_write_stderr(\"\\n\", 1);\n");
                    break;
                case BI_FS_READ_FILE:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; const uint8_t *ag_p = NULL; uint32_t ag_n = 0; bool ag_ok = rt_fs_read_file(ag_s0.ptr, ag_s0.len, &ag_p, &ag_n); if (ag_ok) { ag_str *ag_dst = (ag_str *)ag_s[%u].ptr; ag_dst->ptr = ag_p; ag_dst->len = ag_n; } ag_s[%u].b = ag_ok; }\n",
                            base, base + 1u, base);
                    break;
                case BI_FS_WRITE_FILE:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; ag_str ag_s1 = ag_s[%u].str; ag_s[%u].b = rt_fs_write_file(ag_s0.ptr, ag_s0.len, ag_s1.ptr, ag_s1.len); }\n",
                            base, base + 1u, base);
                    break;
                case BI_FS_EXISTS:
                    buf_fmt(b, "    { ag_str ag_s0 = ag_s[%u].str; ag_s[%u].b = rt_fs_exists(ag_s0.ptr, ag_s0.len); }\n",
                            base, base);
                    break;
                case BI_ARG_COUNT:
                    buf_fmt(b, "    ag_s[%u].i32 = rt_arg_count();\n", base);
                    break;
                case BI_ARG_AT:
                    buf_fmt(b, "    { int32_t ag_a0 = ag_s[%u].i32; const uint8_t *ag_p = NULL; uint32_t ag_n = 0; rt_arg_at(ag_a0, &ag_p, &ag_n); ag_s[%u].str.ptr = ag_p; ag_s[%u].str.len = ag_n; }\n",
                            base, base, base);
                    break;
                case BI_COUNT:
                default:
                    analysis_free(&an);
                    *err = "unknown builtin in C emitter";
                    return false;
                }
                break;
            }
            case BC_STRUCT_NEW: {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t base = (uint32_t)(d - (int32_t)td->nfields);
                uint32_t f;
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                if (boxed) {
                    buf_fmt(b, "    { ag_ty_%u ag_p = (ag_ty_%u)rt_box_alloc(sizeof(struct ag_ty_%u));\n",
                            (unsigned)ins.operand, (unsigned)ins.operand,
                            (unsigned)ins.operand);
                } else {
                    buf_fmt(b, "    { ag_ty_%u ag_t = {0};\n",
                            (unsigned)ins.operand);
                }
                for (f = 0; f < td->nfields; f++) {
                    if (boxed) {
                        buf_fmt(b, "      ag_p->f%u = ag_s[%u].",
                                (unsigned)f, base + f);
                    } else {
                        buf_fmt(b, "      ag_t.f%u = ag_s[%u].",
                                (unsigned)f, base + f);
                    }
                    {
                        TypeId ft = td->field_types[f];
                        Buf tmp;
                        buf_init(&tmp);
                        emit_slot(&tmp, 0, mod, ft);
                        /* extract field suffix after "ag_s[0]." */
                        if (tmp.data != NULL) {
                            const char *dot = strchr(tmp.data, '.');
                            if (dot != NULL) {
                                buf_str(b, dot + 1);
                            }
                        }
                        buf_free(&tmp);
                    }
                    buf_str(b, ";\n");
                }
                if (boxed) {
                    buf_fmt(b, "      ag_s[%u].a%u = ag_p; }\n", base,
                            (unsigned)ins.operand);
                } else {
                    buf_fmt(b, "      ag_s[%u].a%u = ag_t; }\n", base,
                            (unsigned)ins.operand);
                }
                break;
            }
            case BC_ENUM_NEW: {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
                uint32_t nargs = (uint32_t)(ins.imm >> 32);
                const BcVariantDef *vd = &td->variants[variant];
                uint32_t base = (uint32_t)(d - (int32_t)nargs);
                uint32_t f;
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                if (boxed) {
                    buf_fmt(b, "    { ag_ty_%u ag_p = (ag_ty_%u)rt_box_alloc(sizeof(struct ag_ty_%u));\n",
                            (unsigned)ins.operand, (unsigned)ins.operand,
                            (unsigned)ins.operand);
                    buf_fmt(b, "      ag_p->tag = %u;\n", (unsigned)variant);
                } else {
                    buf_fmt(b, "    { ag_ty_%u ag_t = {0};\n",
                            (unsigned)ins.operand);
                    buf_fmt(b, "      ag_t.tag = %u;\n", (unsigned)variant);
                }
                for (f = 0; f < nargs; f++) {
                    TypeId ft = vd->field_types[f];
                    if (boxed) {
                        buf_fmt(b, "      ag_p->u.v%u.f%u = ag_s[%u].",
                                (unsigned)variant, (unsigned)f, base + f);
                    } else {
                        buf_fmt(b, "      ag_t.u.v%u.f%u = ag_s[%u].",
                                (unsigned)variant, (unsigned)f, base + f);
                    }
                    {
                        Buf tmp;
                        buf_init(&tmp);
                        emit_slot(&tmp, 0, mod, ft);
                        if (tmp.data != NULL) {
                            const char *dot = strchr(tmp.data, '.');
                            if (dot != NULL) {
                                buf_str(b, dot + 1);
                            }
                        }
                        buf_free(&tmp);
                    }
                    buf_str(b, ";\n");
                }
                if (boxed) {
                    buf_fmt(b, "      ag_s[%u].a%u = ag_p; }\n", base,
                            (unsigned)ins.operand);
                } else {
                    buf_fmt(b, "      ag_s[%u].a%u = ag_t; }\n", base,
                            (unsigned)ins.operand);
                }
                break;
            }
            case BC_FIELD_GET: {
                const BcTypeDef *td = &mod->types[ins.operand];
                TypeId ft = td->field_types[ins.imm];
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                buf_fmt(b, "    { ");
                emit_value_type(b, mod, ft);
                if (boxed) {
                    buf_fmt(b, " ag_t = ag_s[%d].a%u->f%u; ", d - 1,
                            (unsigned)ins.operand, (unsigned)ins.imm);
                } else {
                    buf_fmt(b, " ag_t = ag_s[%d].a%u.f%u; ", d - 1,
                            (unsigned)ins.operand, (unsigned)ins.imm);
                }
                emit_slot(b, (uint32_t)(d - 1), mod, ft);
                buf_str(b, " = ag_t; }\n");
                break;
            }
            case BC_FIELD_SET: {
                const BcTypeDef *td = &mod->types[ins.operand];
                TypeId ft = td->field_types[ins.imm];
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                if (boxed) {
                    buf_fmt(b, "    ag_s[%d].a%u->f%u = ", d - 2,
                            (unsigned)ins.operand, (unsigned)ins.imm);
                } else {
                    buf_fmt(b, "    ag_s[%d].a%u.f%u = ", d - 2,
                            (unsigned)ins.operand, (unsigned)ins.imm);
                }
                emit_slot(b, (uint32_t)(d - 1), mod, ft);
                buf_str(b, ";\n");
                break;
            }
            case BC_FIELD_SET_LOCAL: {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t field = (uint32_t)(ins.imm >> 32);
                uint32_t slot = (uint32_t)(ins.imm & UINT32_MAX);
                TypeId ft = td->field_types[field];
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                if (boxed) {
                    buf_fmt(b, "    ag_l%u->f%u = ", (unsigned)slot,
                            (unsigned)field);
                } else {
                    buf_fmt(b, "    ag_l%u.f%u = ", (unsigned)slot,
                            (unsigned)field);
                }
                emit_slot(b, (uint32_t)(d - 1), mod, ft);
                buf_str(b, ";\n");
                break;
            }
            case BC_FIELD_SET_REF: {
                const BcTypeDef *td = &mod->types[ins.operand];
                TypeId ft = td->field_types[ins.imm];
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                if (boxed) {
                    buf_fmt(b, "    (*(ag_ty_%u *)ag_s[%d].ptr)->f%u = ",
                            (unsigned)ins.operand, d - 2,
                            (unsigned)ins.imm);
                } else {
                    buf_fmt(b, "    ((ag_ty_%u *)ag_s[%d].ptr)->f%u = ",
                            (unsigned)ins.operand, d - 2,
                            (unsigned)ins.imm);
                }
                emit_slot(b, (uint32_t)(d - 1), mod, ft);
                buf_str(b, ";\n");
                break;
            }
            case BC_ENUM_TAG:
                if (layout_type_is_recursive(mod, (TypeId)ins.operand)) {
                    buf_fmt(b, "    { uint32_t ag_t = ag_s[%d].a%u->tag; ag_s[%d].u32 = ag_t; }\n",
                            d - 1, (unsigned)ins.operand, d - 1);
                } else {
                    buf_fmt(b, "    { uint32_t ag_t = ag_s[%d].a%u.tag; ag_s[%d].u32 = ag_t; }\n",
                            d - 1, (unsigned)ins.operand, d - 1);
                }
                break;
            case BC_ENUM_PAYLOAD: {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
                uint32_t field = (uint32_t)(ins.imm >> 32);
                TypeId pt = td->variants[variant].field_types[field];
                bool boxed = layout_type_is_recursive(mod,
                                                      (TypeId)ins.operand);
                buf_str(b, "    { ");
                emit_value_type(b, mod, pt);
                if (boxed) {
                    buf_fmt(b, " ag_t = ag_s[%d].a%u->u.v%u.f%u; ", d - 1,
                            (unsigned)ins.operand, (unsigned)variant,
                            (unsigned)field);
                } else {
                    buf_fmt(b, " ag_t = ag_s[%d].a%u.u.v%u.f%u; ", d - 1,
                            (unsigned)ins.operand, (unsigned)variant,
                            (unsigned)field);
                }
                emit_slot(b, (uint32_t)(d - 1), mod, pt);
                buf_str(b, " = ag_t; }\n");
                break;
            }
            case BC_EQ_STR:
            case BC_NE_STR: {
                const char *neg = (op == BC_NE_STR) ? "!" : "";
                buf_fmt(b, "    ag_s[%d].b = %srt_str_eq(ag_s[%d].str.ptr, ag_s[%d].str.len, ag_s[%d].str.ptr, ag_s[%d].str.len);\n",
                        d - 2, neg, d - 2, d - 2, d - 1, d - 1);
                break;
            }
            case BC_LT_STR:
            case BC_LE_STR:
            case BC_GT_STR:
            case BC_GE_STR: {
                const char *cop = op == BC_LT_STR ? "<"
                                  : op == BC_LE_STR ? "<="
                                  : op == BC_GT_STR ? ">" : ">=";
                buf_fmt(b, "    ag_s[%d].b = (rt_str_cmp(ag_s[%d].str.ptr, ag_s[%d].str.len, ag_s[%d].str.ptr, ag_s[%d].str.len) %s 0);\n",
                        d - 2, d - 2, d - 2, d - 1, d - 1, cop);
                break;
            }
            case BC_ARRAY_NEW: {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t k;
                uint32_t base = (uint32_t)(d - (int32_t)td->array_len);
                buf_fmt(b, "    { ag_ty_%u ag_t = {0};\n", (unsigned)ins.operand);
                for (k = 0; k < td->array_len; k++) {
                    buf_fmt(b, "      ag_t.d[%u] = ", (unsigned)k);
                    emit_slot(b, base + k, mod, td->base);
                    buf_str(b, ";\n");
                }
                buf_fmt(b, "      ag_s[%u].a%u = ag_t; }\n", base,
                        (unsigned)ins.operand);
                break;
            }
            case BC_ARRAY_GET:
            case BC_ARRAY_GET_NC: {
                const BcTypeDef *td = &mod->types[ins.operand];
                buf_fmt(b, "    { ag_ty_%u ag_t = ag_s[%d].a%u; int64_t ag_i = ag_s[%d].i64; ",
                        (unsigned)ins.operand, d - 2, (unsigned)ins.operand,
                        d - 1);
                if (op == BC_ARRAY_GET) {
                    buf_fmt(b, "if (ag_i < 0 || (uint64_t)ag_i >= %uu) rt_trap(RT_TRAP_R0010); ",
                            (unsigned)td->array_len);
                }
                emit_slot(b, (uint32_t)(d - 2), mod, td->base);
                buf_str(b, " = ag_t.d[ag_i]; }\n");
                break;
            }
            case BC_STR_GET:
                buf_fmt(b, "    { ag_str ag_sv = ag_s[%d].str; int64_t ag_i = ag_s[%d].i64; ag_s[%d].i32 = rt_str_byte_fast(ag_sv.ptr, ag_sv.len, ag_i); }\n",
                        d - 2, d - 1, d - 2);
                break;
            case BC_STR_FROM: {
                TypeId src = (TypeId)ins.operand;
                const char *cfn = NULL;
                const char *field = NULL;
                if (src == TID_STR) {
                    buf_fmt(b, "    { const uint8_t *ag_p = NULL; uint32_t ag_n = 0; rt_str_fmt_str(ag_s[%d].str.ptr, ag_s[%d].str.len, UINT64_C(0x%016" PRIX64 "), &ag_p, &ag_n); ag_s[%d].str.ptr = ag_p; ag_s[%d].str.len = ag_n; }\n",
                            d - 1, d - 1, ins.imm, d - 1, d - 1);
                    break;
                }
                if (ins.imm == 0) {
                    if (src == TID_BOOL) { cfn = "rt_str_from_bool"; field = "b"; }
                    else if (src == TID_I32) { cfn = "rt_str_from_i32"; field = "i32"; }
                    else if (src == TID_I64) { cfn = "rt_str_from_i64"; field = "i64"; }
                    else if (src == TID_U32) { cfn = "rt_str_from_u32"; field = "u32"; }
                    else if (src == TID_U64) { cfn = "rt_str_from_u64"; field = "u64"; }
                    else if (src == TID_F32) { cfn = "rt_str_from_f32"; field = "f32"; }
                    else if (src == TID_F64) { cfn = "rt_str_from_f64"; field = "f64"; }
                    if (cfn == NULL || field == NULL) {
                        analysis_free(&an);
                        *err = "invalid str_from source type";
                        return false;
                    }
                    buf_fmt(b, "    { const uint8_t *ag_p = NULL; uint32_t ag_n = 0; %s(ag_s[%d].%s, &ag_p, &ag_n); ag_s[%d].str.ptr = ag_p; ag_s[%d].str.len = ag_n; }\n",
                            cfn, d - 1, field, d - 1, d - 1);
                    break;
                }
                if (src == TID_BOOL) { cfn = "rt_str_fmt_bool"; field = "b"; }
                else if (src == TID_I32) { cfn = "rt_str_fmt_i32"; field = "i32"; }
                else if (src == TID_I64) { cfn = "rt_str_fmt_i64"; field = "i64"; }
                else if (src == TID_U32) { cfn = "rt_str_fmt_u32"; field = "u32"; }
                else if (src == TID_U64) { cfn = "rt_str_fmt_u64"; field = "u64"; }
                else if (src == TID_F32) { cfn = "rt_str_fmt_f32"; field = "f32"; }
                else if (src == TID_F64) { cfn = "rt_str_fmt_f64"; field = "f64"; }
                if (cfn == NULL || field == NULL) {
                    analysis_free(&an);
                    *err = "invalid str_from source type";
                    return false;
                }
                buf_fmt(b, "    { const uint8_t *ag_p = NULL; uint32_t ag_n = 0; %s(ag_s[%d].%s, UINT64_C(0x%016" PRIX64 "), &ag_p, &ag_n); ag_s[%d].str.ptr = ag_p; ag_s[%d].str.len = ag_n; }\n",
                        cfn, d - 1, field, ins.imm, d - 1, d - 1);
                break;
            }
            case BC_ARRAY_SET_LOCAL:
            case BC_ARRAY_SET_LOCAL_NC: {
                const BcTypeDef *td = &mod->types[ins.operand];
                buf_fmt(b, "    { int64_t ag_i = ag_s[%d].i64; ",
                        d - 2);
                if (op == BC_ARRAY_SET_LOCAL) {
                    buf_fmt(b, "if (ag_i < 0 || (uint64_t)ag_i >= %uu) rt_trap(RT_TRAP_R0010); ",
                            (unsigned)td->array_len);
                }
                buf_fmt(b, "ag_l%u.d[ag_i] = ", (unsigned)ins.imm);
                emit_slot(b, (uint32_t)(d - 1), mod, td->base);
                buf_str(b, "; }\n");
                break;
            }
            case BC_SLOT_LOAD: {
                TypeId st = (TypeId)ins.operand;
                TypeLayout tl;
                const char *wrap = slot_wrapper_name(mod, st);
                if (!layout_type(mod, st, &tl)) {
                    analysis_free(&an);
                    *err = "invalid slot type layout";
                    return false;
                }
                if (wrap == NULL) {
                    buf_str(b, "    { ");
                    emit_value_type(b, mod, st);
                    buf_fmt(b, " ag_t; rt_buf_get_fast(ag_s[%d].buf, ag_s[%d].i64, &ag_t, %uu); ",
                            d - 2, d - 1, (unsigned)tl.size);
                    emit_slot(b, (uint32_t)(d - 2), mod, st);
                    buf_str(b, " = ag_t; }\n");
                    break;
                }
                /* Mirror rt_buf_get_fast's NULL (R0000) and bounds (R0010)
                 * traps, then access the slot through its typed wrapper. */
                buf_str(b, "    { ");
                emit_value_type(b, mod, st);
                buf_fmt(b, " ag_t; RtBuf *ag_b = ag_s[%d].buf;\n", d - 2);
                buf_str(b, "      if (ag_b == NULL) rt_trap(RT_TRAP_R0000);\n");
                buf_fmt(b, "      int64_t ag_i = ag_s[%d].i64;\n", d - 1);
                buf_str(b, "      if ((uint64_t)ag_i >= ag_b->cap) rt_trap(RT_TRAP_R0010);\n");
                buf_str(b, "      const uint8_t *restrict ag_slots = ag_b->slots;\n");
                buf_fmt(b, "      ag_t = ((const %s *)(ag_slots + (size_t)ag_i * %uu))->v;\n",
                        wrap, (unsigned)tl.size);
                emit_slot(b, (uint32_t)(d - 2), mod, st);
                buf_str(b, " = ag_t; }\n");
                break;
            }
            case BC_SLOT_STORE: {
                TypeId st = (TypeId)ins.operand;
                TypeLayout tl;
                const char *wrap = slot_wrapper_name(mod, st);
                if (!layout_type(mod, st, &tl)) {
                    analysis_free(&an);
                    *err = "invalid slot type layout";
                    return false;
                }
                if (wrap == NULL) {
                    buf_str(b, "    { ");
                    emit_value_type(b, mod, st);
                    buf_fmt(b, " ag_t = ");
                    emit_slot(b, (uint32_t)(d - 1), mod, st);
                    buf_fmt(b, "; rt_buf_set_fast(ag_s[%d].buf, ag_s[%d].i64, &ag_t, %uu); }\n",
                            d - 3, d - 2, (unsigned)tl.size);
                    break;
                }
                /* Mirror rt_buf_set_fast's NULL (R0000) and bounds (R0010)
                 * traps, then access the slot through its typed wrapper. */
                buf_str(b, "    { ");
                emit_value_type(b, mod, st);
                buf_str(b, " ag_t = ");
                emit_slot(b, (uint32_t)(d - 1), mod, st);
                buf_str(b, ";\n");
                buf_fmt(b, "      RtBuf *ag_b = ag_s[%d].buf;\n", d - 3);
                buf_str(b, "      if (ag_b == NULL) rt_trap(RT_TRAP_R0000);\n");
                buf_fmt(b, "      int64_t ag_i = ag_s[%d].i64;\n", d - 2);
                buf_str(b, "      if ((uint64_t)ag_i >= ag_b->cap) rt_trap(RT_TRAP_R0010);\n");
                buf_str(b, "      uint8_t *restrict ag_slots = ag_b->slots;\n");
                buf_fmt(b, "      ((%s *)(ag_slots + (size_t)ag_i * %uu))->v = ag_t; }\n",
                        wrap, (unsigned)tl.size);
                break;
            }
            case BC_SLOT_TRY_PUSH: {
                TypeId st = (TypeId)ins.operand;
                TypeLayout tl;
                const char *wrap = slot_wrapper_name(mod, st);
                uint32_t base = (uint32_t)(d - 4);
                if (wrap == NULL || !layout_type(mod, st, &tl)) {
                    analysis_free(&an);
                    *err = "invalid slot type layout";
                    return false;
                }
                buf_str(b, "    { ");
                emit_value_type(b, mod, st);
                buf_fmt(b, " ag_v = ");
                emit_slot(b, (uint32_t)(d - 1), mod, st);
                buf_fmt(b, ";\n      RtBuf *ag_b = ag_s[%u].buf;\n", base);
                buf_str(b, "      uint8_t *restrict ag_slots = (ag_b != NULL) ? ag_b->slots : NULL;\n");
                buf_fmt(b, "      int64_t ag_i = ag_s[%u].i64;\n", base + 1u);
                buf_fmt(b, "      int64_t ag_c = ag_s[%u].i64;\n", base + 2u);
                buf_str(b, "      uint64_t ag_cap = (ag_b != NULL) ? (uint64_t)ag_b->cap : 0u;\n"
                           "      uint64_t ag_lim = ag_c > 0 ? (uint64_t)ag_c : 0u;\n"
                           "      if (ag_lim > ag_cap) ag_lim = ag_cap;\n"
                           "      int64_t ag_r = -1;\n"
                           "      if ((uint64_t)ag_i < ag_lim) {\n");
                buf_fmt(b, "        ((%s *)(ag_slots + (size_t)ag_i * %uu))->v = ag_v;\n",
                        wrap, (unsigned)tl.size);
                buf_str(b, "        ag_r = ag_i + 1;\n"
                           "      }\n");
                buf_fmt(b, "      ag_s[%u].i64 = ag_r; }\n", base);
                break;
            }
            case BC_SLOT_GET_OPT: {
                TypeId st = (TypeId)ins.operand;
                TypeId opt = (TypeId)ins.imm;
                TypeLayout tl;
                const char *wrap = slot_wrapper_name(mod, st);
                uint32_t base = (uint32_t)(d - 3);
                if (wrap == NULL || !layout_type(mod, st, &tl)) {
                    analysis_free(&an);
                    *err = "invalid slot type layout";
                    return false;
                }
                buf_fmt(b, "    { ag_ty_%u ag_o = {0};\n", (unsigned)opt);
                buf_fmt(b, "      RtBuf *ag_b_raw = ag_s[%u].buf;\n", base);
                /* Select the empty-buffer sentinel without a branch so the
                 * field loads below stay unconditional and can be hoisted out
                 * of read loops. */
                buf_str(b, "      uintptr_t ag_b_mask = (uintptr_t)0 - (uintptr_t)(ag_b_raw != NULL);\n"
                           "      const RtBuf *ag_b = (const RtBuf *)(((uintptr_t)ag_b_raw & ag_b_mask) | ((uintptr_t)&ag_buf_zero & ~ag_b_mask));\n");
                buf_str(b, "      uint8_t *restrict ag_slots = ag_b->slots;\n");
                buf_fmt(b, "      int64_t ag_i = ag_s[%u].i64;\n", base + 1u);
                buf_fmt(b, "      int64_t ag_l = ag_s[%u].i64;\n", base + 2u);
                buf_str(b, "      uint64_t ag_cap = (uint64_t)ag_b->cap;\n"
                           "      uint64_t ag_lim = ag_l > 0 ? (uint64_t)ag_l : 0u;\n"
                           "      if (ag_lim > ag_cap) ag_lim = ag_cap;\n"
                           "      if ((uint64_t)ag_i < ag_lim) {\n");
                emit_value_type(b, mod, st);
                buf_fmt(b, " ag_v = ((const %s *)(ag_slots + (size_t)ag_i * %uu))->v;\n",
                        wrap, (unsigned)tl.size);
                buf_str(b, "        ag_o.tag = 1u;\n"
                           "        ag_o.u.v1.f0 = ag_v;\n"
                           "      }\n");
                buf_fmt(b, "      ag_s[%u].a%u = ag_o; }\n",
                        base, (unsigned)opt);
                break;
            }
            case BC_MAKE_REF:
                buf_fmt(b, "    ag_s[%d].ptr = (void *)&ag_l%u;\n", d,
                        (unsigned)ins.operand);
                break;
            case BC_MAKE_SLICE: {
                TypeId st = (TypeId)ins.operand;
                TypeId at;
                if ((size_t)st >= mod->ntypes ||
                    !is_slice_kind(mod, st) ||
                    ins.imm >= fn->local_count) {
                    analysis_free(&an);
                    *err = "invalid slice creation in C emitter";
                    return false;
                }
                at = fn->local_types[ins.imm];
                if ((size_t)at >= mod->ntypes ||
                    mod->types[at].kind != (uint32_t)TY_ARRAY) {
                    analysis_free(&an);
                    *err = "invalid slice source array in C emitter";
                    return false;
                }
                buf_fmt(b, "    ag_s[%d].slice.ptr = (void *)&ag_l%u.d[0];\n",
                        d, (unsigned)ins.imm);
                buf_fmt(b, "    ag_s[%d].slice.len = UINT64_C(%u);\n", d,
                        (unsigned)mod->types[at].array_len);
                break;
            }
            case BC_SLICE_NEW: {
                TypeId st = (TypeId)ins.operand;
                uint32_t count = (uint32_t)ins.imm;
                TypeId elem;
                TypeLayout tl;
                uint32_t k;
                uint32_t base = (uint32_t)(d - (int32_t)count);
                if ((size_t)st >= mod->ntypes ||
                    !is_slice_kind(mod, st)) {
                    analysis_free(&an);
                    *err = "invalid slice literal type in C emitter";
                    return false;
                }
                elem = mod->types[st].base;
                if (!layout_type(mod, elem, &tl)) {
                    analysis_free(&an);
                    *err = "invalid slice element layout in C emitter";
                    return false;
                }
                buf_fmt(b, "    { void *ag_p = rt_slice_alloc(UINT64_C(%u), %uu); ",
                        (unsigned)count, (unsigned)tl.size);
                emit_value_type(b, mod, elem);
                buf_str(b, " *ag_d = (");
                emit_value_type(b, mod, elem);
                buf_str(b, " *)ag_p; (void)ag_d;\n");
                for (k = 0; k < count; k++) {
                    buf_fmt(b, "      ag_d[%u] = ", (unsigned)k);
                    emit_slot(b, base + k, mod, elem);
                    buf_str(b, ";\n");
                }
                buf_fmt(b, "      ag_s[%u].slice.ptr = ag_p;\n", base);
                buf_fmt(b, "      ag_s[%u].slice.len = UINT64_C(%u); }\n",
                        base, (unsigned)count);
                break;
            }
            case BC_SLICE_GET: {
                TypeId st = stack_type_before(&an, pc, (uint32_t)d, d - 2);
                TypeId elem;
                if (st == TID_INVALID || !is_slice_kind(mod, st)) {
                    analysis_free(&an);
                    *err = "invalid slice get type in C emitter";
                    return false;
                }
                elem = mod->types[st].base;
                buf_fmt(b, "    { ag_slice ag_sv = ag_s[%d].slice; int64_t ag_i = ag_s[%d].i64;\n",
                        d - 2, d - 1);
                buf_str(b, "      if (ag_i < 0 || (uint64_t)ag_i >= ag_sv.len || ag_sv.ptr == NULL) rt_trap(RT_TRAP_R0010);\n");
                buf_str(b, "      ");
                emit_value_type(b, mod, elem);
                buf_str(b, " ag_t = ((");
                emit_value_type(b, mod, elem);
                buf_str(b, " *)ag_sv.ptr)[(size_t)ag_i];\n      ");
                emit_slot(b, (uint32_t)(d - 2), mod, elem);
                buf_str(b, " = ag_t; }\n");
                break;
            }
            case BC_DEREF_LOAD: {
                TypeId ref_ty = stack_type_before(&an, pc, (uint32_t)d,
                                                  d - 1);
                TypeId base;
                if (ref_ty == TID_INVALID ||
                    (!is_ref_kind(mod, ref_ty) &&
                     !is_ptr_kind(mod, ref_ty))) {
                    analysis_free(&an);
                    *err = "invalid deref load type";
                    return false;
                }
                base = mod->types[ref_ty].base;
                if (is_ptr_kind(mod, ref_ty)) {
                    buf_str(b, "    { ");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " *ag_p = (");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " *)ag_s[%d].ptr; rt_ptr_check(ag_p); ", d - 1);
                    emit_slot(b, (uint32_t)(d - 1), mod, base);
                    buf_str(b, " = *ag_p; }\n");
                } else {
                    if (!track_frames && (size_t)base < (size_t)mod->ntypes &&
                        mod->types[base].kind == (uint32_t)TY_STRUCT &&
                        !layout_type_is_recursive(mod, base) &&
                        pc + 2u < fn->code_len &&
                        an.reachable[pc + 1u] && !an.edge_target[pc + 1u] &&
                        an.depth[pc + 1u] == d &&
                        fn->code[pc + 1u].op == (uint8_t)BC_FIELD_GET &&
                        (TypeId)fn->code[pc + 1u].operand == base &&
                        fn->code[pc + 1u].imm < mod->types[base].nfields) {
                        TypeId aft = mod->types[base]
                                         .field_types[fn->code[pc + 1u].imm];
                        SimpleArrayIndex sidx;
                        if ((size_t)aft < (size_t)mod->ntypes &&
                            mod->types[aft].kind == (uint32_t)TY_ARRAY &&
                            match_simple_array_index(fn, &an, pc + 2u, d,
                                                     &sidx)) {
                            uint32_t get_pc = pc + 2u + sidx.nins;
                            if (get_pc < fn->code_len &&
                                an.reachable[get_pc] &&
                                !an.edge_target[get_pc] &&
                                an.depth[get_pc] == (int32_t)(d + 1) &&
                                (fn->code[get_pc].op ==
                                     (uint8_t)BC_ARRAY_GET ||
                                 fn->code[get_pc].op ==
                                     (uint8_t)BC_ARRAY_GET_NC) &&
                                (TypeId)fn->code[get_pc].operand == aft &&
                                emit_fused_array_get(
                                    b, mod, fn, &an, &fn->code[get_pc], aft,
                                    ARR_ELEM_DEREF_FIELD, 0u,
                                    (uint32_t)(d - 1), base,
                                    (uint32_t)fn->code[pc + 1u].imm, &sidx,
                                    d - 1, source_path, &last_line)) {
                                pc = get_pc;
                                break;
                            }
                        }
                    }
                    if (agg_type_is_aggregate(mod, base)) {
                        BcInstr fused;
                        if (agg_fuse_next(mod, fn, &an, pc, base,
                                          (uint32_t)(d - 1), &fused)) {
                            if (!emit_fused_agg_access(b, mod, base, &fused,
                                                       true, (uint32_t)(d - 1),
                                                       0u, (uint32_t)(d - 1))) {
                                analysis_free(&an);
                                *err = "invalid fused aggregate deref load";
                                return false;
                            }
                            pc++;
                            break;
                        }
                    }
                    buf_str(b, "    { ");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " ag_t = *(");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " *)ag_s[%d].ptr; ", d - 1);
                    emit_slot(b, (uint32_t)(d - 1), mod, base);
                    buf_str(b, " = ag_t; }\n");
                }
                break;
            }
            case BC_DEREF_STORE: {
                TypeId ref_ty = stack_type_before(&an, pc, (uint32_t)d,
                                                  d - 2);
                TypeId base;
                if (ref_ty == TID_INVALID ||
                    (!is_ref_kind(mod, ref_ty) &&
                     !is_ptr_kind(mod, ref_ty))) {
                    analysis_free(&an);
                    *err = "invalid deref store type";
                    return false;
                }
                base = mod->types[ref_ty].base;
                if (is_ptr_kind(mod, ref_ty)) {
                    buf_str(b, "    { ");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " *ag_p = (");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " *)ag_s[%d].ptr; rt_ptr_check(ag_p); *ag_p = ",
                            d - 2);
                    emit_slot(b, (uint32_t)(d - 1), mod, base);
                    buf_str(b, "; }\n");
                } else {
                    buf_str(b, "    *(");
                    emit_value_type(b, mod, base);
                    buf_fmt(b, " *)ag_s[%d].ptr = ", d - 2);
                    emit_slot(b, (uint32_t)(d - 1), mod, base);
                    buf_str(b, ";\n");
                }
                break;
            }
            case BC_SLICE_SET: {
                TypeId st = stack_type_before(&an, pc, (uint32_t)d, d - 3);
                TypeId elem;
                if (st == TID_INVALID || !is_slice_kind(mod, st)) {
                    analysis_free(&an);
                    *err = "invalid slice set type in C emitter";
                    return false;
                }
                if (mod->types[st].kind != (uint32_t)TY_SLICE_MUT) {
                    analysis_free(&an);
                    *err = "slice write is not mutable";
                    return false;
                }
                elem = mod->types[st].base;
                buf_fmt(b, "    { ag_slice ag_sv = ag_s[%d].slice; int64_t ag_i = ag_s[%d].i64;\n",
                        d - 3, d - 2);
                buf_str(b, "      if (ag_i < 0 || (uint64_t)ag_i >= ag_sv.len || ag_sv.ptr == NULL) rt_trap(RT_TRAP_R0010);\n");
                buf_str(b, "      ((");
                emit_value_type(b, mod, elem);
                buf_str(b, " *)ag_sv.ptr)[(size_t)ag_i] = ");
                emit_slot(b, (uint32_t)(d - 1), mod, elem);
                buf_str(b, "; }\n");
                break;
            }
            case BC_SLICE_RANGE: {
                TypeId st = stack_type_before(&an, pc, (uint32_t)d, d - 3);
                TypeId elem;
                TypeLayout tl;
                if (st == TID_INVALID || !is_slice_kind(mod, st)) {
                    analysis_free(&an);
                    *err = "invalid slice range type in C emitter";
                    return false;
                }
                elem = mod->types[st].base;
                if (!layout_type(mod, elem, &tl)) {
                    analysis_free(&an);
                    *err = "invalid slice range element layout";
                    return false;
                }
                buf_fmt(b, "    { ag_slice ag_sv = ag_s[%d].slice; int64_t ag_lo = ag_s[%d].i64; int64_t ag_hi = ag_s[%d].i64;\n",
                        d - 3, d - 2, d - 1);
                buf_str(b, "      if (ag_lo < 0 || ag_hi < ag_lo || (uint64_t)ag_hi > ag_sv.len) rt_trap(RT_TRAP_R0010);\n");
                buf_str(b, "      { void *ag_p = ag_sv.ptr == NULL ? NULL : (void *)((uintptr_t)ag_sv.ptr + (uintptr_t)ag_lo * ");
                buf_fmt(b, "%uu);\n", (unsigned)tl.size);
                buf_fmt(b, "        ag_s[%d].slice.ptr = ag_p; ag_s[%d].slice.len = (uint64_t)(ag_hi - ag_lo); } }\n",
                        d - 3, d - 3);
                break;
            }
            case BC_SLICE_LEN: {
                buf_fmt(b, "    { uint64_t ag_n = ag_s[%d].slice.len; ag_s[%d].i64 = (int64_t)ag_n; }\n",
                        d - 1, d - 1);
                break;
            }
            case BC_PTR_NULL:
                buf_fmt(b, "    ag_s[%d].ptr = NULL;\n", d);
                break;
            case BC_PTR_ADD:
            case BC_PTR_SUB: {
                TypeId pt = (TypeId)ins.operand;
                TypeId elem;
                TypeLayout tl;
                if ((size_t)pt >= mod->ntypes || !is_ptr_kind(mod, pt)) {
                    analysis_free(&an);
                    *err = "invalid pointer arithmetic type in C emitter";
                    return false;
                }
                elem = mod->types[pt].base;
                if (!layout_type(mod, elem, &tl)) {
                    analysis_free(&an);
                    *err = "invalid pointer element layout";
                    return false;
                }
                if (op == BC_PTR_SUB) {
                    buf_fmt(b, "    { int64_t ag_n = ag_s[%d].i64; if (ag_n == INT64_MIN) rt_trap(RT_TRAP_R0002); ag_s[%d].ptr = rt_ptr_add(ag_s[%d].ptr, -ag_n, %uu); }\n",
                            d - 1, d - 2, d - 2, (unsigned)tl.size);
                } else {
                    buf_fmt(b, "    { int64_t ag_n = ag_s[%d].i64; ag_s[%d].ptr = rt_ptr_add(ag_s[%d].ptr, ag_n, %uu); }\n",
                            d - 1, d - 2, d - 2, (unsigned)tl.size);
                }
                break;
            }
            case BC_CAST: {
                TypeId src = stack_type_before(&an, pc, (uint32_t)d, d - 1);
                TypeId dst = (TypeId)ins.operand;
                TypeKind sk;
                TypeKind dk;
                if (src == TID_INVALID || (size_t)dst >= mod->ntypes) {
                    analysis_free(&an);
                    *err = "invalid cast types in C emitter";
                    return false;
                }
                sk = (TypeKind)mod->types[src].kind;
                dk = (TypeKind)mod->types[dst].kind;
                if (dk == TY_PTR || dk == TY_PTR_MUT) {
                    if (sk == TY_SLICE_SHARED || sk == TY_SLICE_MUT) {
                        buf_fmt(b, "    ag_s[%d].ptr = ag_s[%d].slice.ptr;\n",
                                d - 1, d - 1);
                    } else if (sk == TY_REF_SHARED || sk == TY_REF_MUT ||
                               sk == TY_PTR || sk == TY_PTR_MUT) {
                        /* reference and raw pointer both live in the ptr slot */
                    } else {
                        analysis_free(&an);
                        *err = "invalid pointer cast source in C emitter";
                        return false;
                    }
                    break;
                }
                if (dk != TY_I32 && dk != TY_I64 && dk != TY_U32 &&
                    dk != TY_U64 && dk != TY_F32 && dk != TY_F64) {
                    analysis_free(&an);
                    *err = "invalid cast target in C emitter";
                    return false;
                }
                if (sk == TY_F32 || sk == TY_F64) {
                    const char *sf = sk == TY_F32 ? "f32" : "f64";
                    const char *sname = sk == TY_F32 ? "rt_f32_to" : "rt_f64_to";
                    if (dk == TY_F32) {
                        if (sk == TY_F32) {
                            buf_fmt(b, "    ag_s[%d].f32 = ag_s[%d].f32;\n",
                                    d - 1, d - 1);
                        } else {
                            buf_fmt(b, "    ag_s[%d].f32 = rt_f32_from_f64(ag_s[%d].f64);\n",
                                    d - 1, d - 1);
                        }
                    } else if (dk == TY_F64) {
                        if (sk == TY_F64) {
                            buf_fmt(b, "    ag_s[%d].f64 = ag_s[%d].f64;\n",
                                    d - 1, d - 1);
                        } else {
                            buf_fmt(b, "    ag_s[%d].f64 = rt_f64_from_f32(ag_s[%d].f32);\n",
                                    d - 1, d - 1);
                        }
                    } else if (dk == TY_I32) {
                        buf_fmt(b, "    ag_s[%d].i32 = %s_i32(ag_s[%d].%s);\n",
                                d - 1, sname, d - 1, sf);
                    } else if (dk == TY_I64) {
                        buf_fmt(b, "    ag_s[%d].i64 = %s_i64(ag_s[%d].%s);\n",
                                d - 1, sname, d - 1, sf);
                    } else if (dk == TY_U32) {
                        buf_fmt(b, "    ag_s[%d].u32 = %s_u32(ag_s[%d].%s);\n",
                                d - 1, sname, d - 1, sf);
                    } else {
                        buf_fmt(b, "    ag_s[%d].u64 = %s_u64(ag_s[%d].%s);\n",
                                d - 1, sname, d - 1, sf);
                    }
                    break;
                }
                if (sk != TY_BOOL && sk != TY_I32 && sk != TY_I64 &&
                    sk != TY_U32 && sk != TY_U64) {
                    analysis_free(&an);
                    *err = "invalid cast source in C emitter";
                    return false;
                }
                buf_str(b, "    { uint64_t ag_raw = 0;\n");
                switch (sk) {
                case TY_BOOL:
                    buf_fmt(b, "      ag_raw = ag_s[%d].b ? 1u : 0u;\n", d - 1);
                    break;
                case TY_I32:
                    buf_fmt(b, "      ag_raw = (uint64_t)(int64_t)ag_s[%d].i32;\n", d - 1);
                    break;
                case TY_I64:
                    buf_fmt(b, "      ag_raw = (uint64_t)ag_s[%d].i64;\n", d - 1);
                    break;
                case TY_U32:
                    buf_fmt(b, "      ag_raw = (uint64_t)ag_s[%d].u32;\n", d - 1);
                    break;
                default:
                    buf_fmt(b, "      ag_raw = ag_s[%d].u64;\n", d - 1);
                    break;
                }
                if (dk == TY_F32 || dk == TY_F64) {
                    bool signed_src = sk == TY_I32 || sk == TY_I64;
                    const char *conv = dk == TY_F32
                                           ? (signed_src ? "rt_f32_from_i64"
                                                         : "rt_f32_from_u64")
                                           : (signed_src ? "rt_f64_from_i64"
                                                         : "rt_f64_from_u64");
                    buf_fmt(b, "      ag_s[%d].%s = %s(%sag_raw); }\n",
                            d - 1, dk == TY_F32 ? "f32" : "f64", conv,
                            signed_src ? "(int64_t)" : "");
                    break;
                }
                switch (dk) {
                case TY_I32:
                    buf_fmt(b, "      ag_s[%d].i32 = rt_bits_i32((uint32_t)ag_raw); }\n", d - 1);
                    break;
                case TY_I64:
                    buf_fmt(b, "      ag_s[%d].i64 = rt_bits_i64(ag_raw); }\n", d - 1);
                    break;
                case TY_U32:
                    buf_fmt(b, "      ag_s[%d].u32 = (uint32_t)ag_raw; }\n", d - 1);
                    break;
                default:
                    buf_fmt(b, "      ag_s[%d].u64 = ag_raw; }\n", d - 1);
                    break;
                }
                break;
            }
            case BC_SPAWN: {
                const BcFunction *callee = &mod->funcs[ins.operand];
                uint32_t nargs = (uint32_t)(ins.imm & BC_SPAWN_NARGS_MASK);
                bool is_async = (ins.imm & BC_SPAWN_ASYNC_FLAG) != 0;
                uint32_t base = (uint32_t)(d - (int32_t)nargs);
                uint32_t k;
                buf_fmt(b, "    { ag_spawn_args_%u *ag_a = (ag_spawn_args_%u *)rt_alloc_checked(sizeof(*ag_a));\n",
                        (unsigned)ins.operand, (unsigned)ins.operand);
                if (nargs == 0) {
                    buf_str(b, "      ag_a->d = 0;\n");
                }
                for (k = 0; k < nargs; k++) {
                    buf_fmt(b, "      ag_a->a%u = ", (unsigned)k);
                    emit_slot(b, base + k, mod, callee->local_types[k]);
                    buf_str(b, ";\n");
                }
                buf_fmt(b, "      ag_s[%u].thread = %s(ag_spawn_trampoline_%u, ag_a); }\n",
                        base, is_async ? "rt_task_spawn" : "rt_thread_spawn",
                        (unsigned)ins.operand);
                break;
            }
            case BC_SCOPE_ENTER:
                buf_str(b, "    rt_scope_enter();\n");
                break;
            case BC_SCOPE_EXIT:
                buf_str(b, "    rt_scope_exit();\n");
                break;
            case BC_SCOPE_TRACK:
                buf_fmt(b, "    rt_scope_track(ag_s[%d].thread);\n", d - 1);
                break;
            case BC_SELECT_BEGIN:
                buf_str(b, "    rt_select_begin();\n");
                break;
            case BC_SELECT_ARM:
                if (ins.operand == 0u) {
                    buf_fmt(b, "    rt_select_add_recv(ag_s[%d].chan, ag_s[%d].ptr);\n",
                            d - 2, d - 1);
                } else if (ins.operand == 1u) {
                    TypeId vt = stack_type_before(&an, pc, (uint32_t)d, d - 1);
                    buf_fmt(b, "    rt_select_add_send(ag_s[%d].chan, ", d - 2);
                    emit_address_slot(b, (uint32_t)(d - 1), mod, vt);
                    buf_str(b, ");\n");
                } else if (ins.operand == 2u) {
                    buf_fmt(b, "    rt_select_add_closed(ag_s[%d].chan);\n",
                            d - 1);
                } else {
                    buf_str(b, "    rt_select_add_default();\n");
                }
                break;
            case BC_SELECT_RUN:
                buf_fmt(b, "    ag_s[%d].i64 = rt_select_run();\n", d);
                break;
            case BC_MAKE_CLOSURE: {
                uint32_t target = ins.operand;
                TypeId ft = BC_CLOSURE_IMM_TYPE(ins.imm);
                uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins.imm);
                const BcTypeDef *ftd;
                uint32_t base;
                uint32_t cj;
                if ((size_t)target >= (size_t)mod->nfuncs ||
                    (size_t)ft >= (size_t)mod->ntypes) {
                    analysis_free(&an);
                    *err = "invalid closure creation in C emitter";
                    return false;
                }
                ftd = &mod->types[ft];
                base = (uint32_t)(d - (int32_t)ncap);
                if (ncap == 0) {
                    buf_fmt(b, "    ag_s[%u].c_fn.invoke = &ag_invoke_%u;\n",
                            base, (unsigned)target);
                    buf_fmt(b, "    ag_s[%u].c_fn.env = NULL;\n", base);
                } else {
                    buf_fmt(b, "    { ag_env_%u *ag_e = (ag_env_%u *)rt_box_alloc(sizeof(ag_env_%u));\n",
                            (unsigned)target, (unsigned)target,
                            (unsigned)target);
                    for (cj = 0; cj < ncap; cj++) {
                        TypeId ct = mod->funcs[target].local_types[
                            ftd->nfields + cj];
                        buf_fmt(b, "      ag_e->c%u = ", (unsigned)cj);
                        emit_slot(b, base + cj, mod, ct);
                        buf_str(b, ";\n");
                    }
                    buf_fmt(b, "      ag_s[%u].c_fn.invoke = &ag_invoke_%u;\n",
                            base, (unsigned)target);
                    buf_fmt(b, "      ag_s[%u].c_fn.env = ag_e; }\n", base);
                }
                break;
            }
            case BC_CALL_FN: {
                TypeId ft = (TypeId)ins.operand;
                const BcTypeDef *ftd;
                uint32_t np;
                uint32_t fn_slot;
                uint32_t base;
                uint32_t cj;
                if ((size_t)ft >= (size_t)mod->ntypes ||
                    mod->types[ft].kind != (uint32_t)TY_FN) {
                    analysis_free(&an);
                    *err = "invalid indirect call in C emitter";
                    return false;
                }
                ftd = &mod->types[ft];
                np = ftd->nfields;
                fn_slot = (uint32_t)(d - 1);
                base = (uint32_t)(d - 1 - (int32_t)np);
                buf_str(b, "    { ");
                if (np > 0) {
                    buf_fmt(b, "const void *const ag_args[%u] = { ",
                            (unsigned)np);
                    for (cj = 0; cj < np; cj++) {
                        if (cj > 0) {
                            buf_str(b, ", ");
                        }
                        buf_str(b, "(const void *)");
                        emit_address_slot(b, base + cj, mod,
                                          ftd->field_types[cj]);
                    }
                    buf_str(b, " };\n");
                } else {
                    buf_str(b, "const void *const *ag_args = NULL;\n");
                }
                if (ftd->base != (TypeId)TID_VOID) {
                    buf_str(b, "      ");
                    emit_value_type(b, mod, (TypeId)ftd->base);
                    buf_str(b, " ag_r = {0};\n");
                    buf_fmt(b, "      ag_s[%u].c_fn.invoke(ag_s[%u].c_fn.env, ag_args, &ag_r);\n",
                            fn_slot, fn_slot);
                    buf_str(b, "      ");
                    emit_slot(b, base, mod, (TypeId)ftd->base);
                    buf_str(b, " = ag_r; }\n");
                } else {
                    buf_fmt(b, "      ag_s[%u].c_fn.invoke(ag_s[%u].c_fn.env, ag_args, NULL); }\n",
                            fn_slot, fn_slot);
                }
                break;
            }
            case BC_RETURN_VALUE:
                if (track_frames) {
                    buf_str(b, "    { rt_frame_leave(); return ");
                    emit_slot(b, (uint32_t)(d - 1), mod, fn->ret_type);
                    buf_str(b, "; }\n");
                } else {
                    buf_str(b, "    return ");
                    emit_slot(b, (uint32_t)(d - 1), mod, fn->ret_type);
                    buf_str(b, ";\n");
                }
                break;
            case BC_RETURN_VOID:
                if (track_frames) {
                    buf_str(b, "    rt_frame_leave();\n    return;\n");
                } else {
                    buf_str(b, "    return;\n");
                }
                break;
            case BC_TRAP_INTERNAL:
                buf_str(b, "    rt_trap(RT_TRAP_R0000);\n");
                break;
            case BC_CONTRACT_CHECK: {
                int trap_code;
                switch ((ContractKind)ins.operand) {
                case CONTRACT_REQUIRES: trap_code = RT_TRAP_R0006; break;
                case CONTRACT_ENSURES: trap_code = RT_TRAP_R0007; break;
                case CONTRACT_INVARIANT: trap_code = RT_TRAP_R0008; break;
                case CONTRACT_DECREASES: trap_code = RT_TRAP_R0009; break;
                default:
                    analysis_free(&an);
                    *err = "invalid contract check in C emitter";
                    return false;
                }
                buf_fmt(b, "    if (!ag_s[%d].b) rt_trap((RtTrap)%d);\n",
                        d - 1, trap_code);
                break;
            }
            case BC_THROW: {
                TypeId et = (TypeId)ins.operand;
                if ((size_t)et >= (size_t)mod->ntypes ||
                    d < 1) {
                    analysis_free(&an);
                    *err = "invalid throw in C emitter";
                    return false;
                }
                buf_fmt(b, "    { uint32_t ag_etag = ag_s[%d].a%u.tag;\n",
                        d - 1, (unsigned)et);
                buf_fmt(b, "      if (ag_etag == 0u) { ag_str ag_es = ag_s[%d].a%u.u.v0.f0; rt_exc_throw_str(ag_etag, ag_es.ptr, ag_es.len); }\n",
                        d - 1, (unsigned)et);
                buf_fmt(b, "      else { rt_exc_throw_i64(ag_etag, ag_s[%d].a%u.u.v1.f0); } }\n",
                        d - 1, (unsigned)et);
                break;
            }
            case BC_EXC_CHECK:
                buf_fmt(b, "    if (rt_exc_pending()) goto L%u;\n",
                        (unsigned)ins.operand);
                break;
            case BC_EXC_TAKE: {
                uint32_t slot = ins.operand;
                buf_fmt(b, "    { RtException ag_ex = rt_exc_take();\n");
                buf_fmt(b, "      ag_l%u.tag = ag_ex.tag;\n", (unsigned)slot);
                buf_fmt(b, "      if (ag_ex.tag == 0u) { ag_l%u.u.v0.f0.ptr = ag_ex.str; ag_l%u.u.v0.f0.len = ag_ex.str_len; }\n",
                        (unsigned)slot, (unsigned)slot);
                buf_fmt(b, "      else { ag_l%u.u.v1.f0 = ag_ex.i64; } }\n",
                        (unsigned)slot);
                break;
            }
            case BC_ZERO:
                buf_str(b, "    ");
                emit_zero_slot(b, (uint32_t)d, mod, (TypeId)ins.operand);
                buf_str(b, "\n");
                break;
            default:
                analysis_free(&an);
                *err = "unsupported opcode in C emitter";
                return false;
            }
        }
        }
        buf_str(b, "    rt_trap(RT_TRAP_R0000);\n}\n\n");
        analysis_free(&an);
    }

    if (!emit_export_wrappers(b, mod, err)) {
        return false;
    }

    /* Process entry wrapper. */
    if (!emit_main) {
        return !b->failed;
    }
    buf_str(b, "int main(int argc, char **argv) {\n");
    buf_fmt(b, "    rt_set_trap_report_frames(%s);\n",
            trap_frames ? "true" : "false");
    buf_str(b, "    rt_set_program_args(argc, argv);\n");
    for (i = 0; i < mod->nstrings; i++) {
        buf_fmt(b, "    (void)ag_strtab_%u;\n", (unsigned)i);
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if ((mod->funcs[i].flags & BC_FUNC_EXTERN) == 0) {
            buf_str(b, "    (void)&");
            emit_fn_name(b, &mod->funcs[i], i);
            buf_str(b, ";\n");
        }
    }
    if (mod->init_index != UINT32_MAX) {
        buf_str(b, "    ");
        emit_fn_name(b, &mod->funcs[mod->init_index], mod->init_index);
        buf_str(b, "();\n");
    }
    buf_str(b, "    int32_t ag_rc = ");
    emit_fn_name(b, &mod->funcs[mod->main_index], mod->main_index);
    buf_str(b, "();\n");
    if (mod->fini_index != UINT32_MAX) {
        buf_str(b, "    ");
        emit_fn_name(b, &mod->funcs[mod->fini_index], mod->fini_index);
        buf_str(b, "();\n");
    }
    buf_str(b, "    if (rt_exc_pending()) rt_exc_trap_uncaught();\n");
    buf_str(b, "    return (int)((uint32_t)ag_rc & 0xFFu);\n}\n");
    return !b->failed;
}


static bool header_emit_struct(Buf *b, const Program *prog,
                               const BcModule *mod, TypeId id, uint8_t *state,
                               const char **err) {
    const StructDecl *sd;
    uint32_t fi;
    TypeLayout tl;
    if ((size_t)id >= (size_t)mod->ntypes || (size_t)id >= prog->ntypes) {
        *err = "header type out of range";
        return false;
    }
    if ((TypeKind)mod->types[id].kind != TY_STRUCT) {
        return true;
    }
    if (state[id] == 2u) {
        return true;
    }
    if (state[id] == 1u) {
        *err = "recursive repr(c) struct in header";
        return false;
    }
    state[id] = 1u;
    sd = prog->types[id].st;
    if (sd == NULL || sd->name.len == 0 || sd->nfields == 0) {
        *err = "invalid exported struct";
        return false;
    }
    for (fi = 0; fi < sd->nfields; fi++) {
        TypeId ft = sd->fields[fi].type.resolved;
        if ((size_t)ft < (size_t)mod->ntypes &&
            mod->types[ft].kind == (uint32_t)TY_STRUCT) {
            if (!header_emit_struct(b, prog, mod, ft, state, err)) {
                return false;
            }
        }
    }
    buf_str(b, "struct ");
    buf_bytes(b, (const char *)sd->name.data, sd->name.len);
    buf_str(b, " {\n");
    for (fi = 0; fi < sd->nfields; fi++) {
        TypeId ft = sd->fields[fi].type.resolved;
        buf_str(b, "    ");
        if (!emit_c_abi_type(b, mod, prog, ft, err)) {
            return false;
        }
        buf_fmt(b, " %.*s;\n", (int)sd->fields[fi].name.len,
                (const char *)sd->fields[fi].name.data);
    }
    buf_str(b, "};\n");
    if (layout_type(mod, id, &tl)) {
        buf_str(b, "#if !defined(__cplusplus) && defined(__STDC_VERSION__) && "
                   "__STDC_VERSION__ >= 201112L\n");
        buf_fmt(b, "_Static_assert(sizeof(%.*s) == %uu, \"Aegir repr(c) "
                   "layout: %.*s\");\n",
                (int)sd->name.len, (const char *)sd->name.data,
                (unsigned)tl.size, (int)sd->name.len,
                (const char *)sd->name.data);
        buf_fmt(b, "_Static_assert(_Alignof(%.*s) == %uu, \"Aegir repr(c) "
                   "align: %.*s\");\n",
                (int)sd->name.len, (const char *)sd->name.data,
                (unsigned)tl.align, (int)sd->name.len,
                (const char *)sd->name.data);
        for (fi = 0; fi < sd->nfields; fi++) {
            uint32_t off = 0;
            if (!layout_struct_field(mod, id, fi, &off, NULL)) {
                *err = "invalid repr(c) field layout";
                return false;
            }
            buf_fmt(b, "_Static_assert(offsetof(%.*s, %.*s) == %uu, "
                       "\"Aegir repr(c) field offset: %.*s.%.*s\");\n",
                    (int)sd->name.len, (const char *)sd->name.data,
                    (int)sd->fields[fi].name.len,
                    (const char *)sd->fields[fi].name.data,
                    (unsigned)off, (int)sd->name.len,
                    (const char *)sd->name.data,
                    (int)sd->fields[fi].name.len,
                    (const char *)sd->fields[fi].name.data);
        }
        buf_str(b, "#endif\n");
    }
    state[id] = 2u;
    return true;
}

bool emit_c_header(const Program *prog, const BcModule *mod,
                   char **out_data, size_t *out_len, const char **err) {
    Buf b;
    uint8_t *state;
    uint8_t *mark;
    size_t i;
    size_t ni;
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (prog == NULL || mod == NULL || prog->ntypes != mod->ntypes) {
        *err = "header emission requires a lowered module";
        return false;
    }
    buf_init(&b);
    buf_str(&b, "/* Generated by Aegir " AEGIR_VERSION
                "; do not edit. */\n"
                "#ifndef AEGIR_GENERATED_HEADER\n"
                "#define AEGIR_GENERATED_HEADER\n"
                "#include <stdbool.h>\n"
                "#include <stddef.h>\n"
                "#include <stdint.h>\n"
                "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n"
                "typedef struct ag_str { const uint8_t *ptr; uint32_t len; } ag_str;\n"
                "typedef struct ag_slice { void *ptr; uint64_t len; } ag_slice;\n"
                "#if !defined(__cplusplus) && defined(__STDC_VERSION__) && "
                "__STDC_VERSION__ >= 201112L\n"
                "_Static_assert(sizeof(ag_str) == 16u, \"ag_str layout\");\n"
                "_Static_assert(sizeof(ag_slice) == 16u, \"ag_slice layout\");\n"
                "#endif\n\n"
                "/* Runtime FFI ownership and C-string marshalling helpers. */\n"
                "void *rt_ffi_alloc(uint64_t size);\n"
                "void rt_ffi_free(void *ptr);\n"
                "uint64_t rt_ffi_strlen(void *s);\n"
                "void rt_ffi_str_copy(void *s, const uint8_t **out_ptr, "
                "uint32_t *out_len);\n"
                "void *rt_ffi_str_to_cstr(const uint8_t *ptr, uint32_t len);\n"
                "static inline void *ag_alloc(uint64_t size) "
                "{ return rt_ffi_alloc(size); }\n"
                "static inline void ag_free(void *ptr) "
                "{ rt_ffi_free(ptr); }\n"
                "static inline ag_str ag_str_from_cstr(const char *s) {\n"
                "    ag_str out;\n"
                "    out.ptr = NULL;\n"
                "    out.len = 0;\n"
                "    if (s != NULL) {\n"
                "        out.ptr = (const uint8_t *)s;\n"
                "        out.len = (uint32_t)rt_ffi_strlen((void *)s);\n"
                "    }\n"
                "    return out;\n"
                "}\n"
                "static inline ag_str ag_str_from_cstr_copy(const char *s) {\n"
                "    ag_str out;\n"
                "    const uint8_t *p = NULL;\n"
                "    uint32_t n = 0;\n"
                "    if (s != NULL) {\n"
                "        rt_ffi_str_copy((void *)s, &p, &n);\n"
                "    }\n"
                "    out.ptr = p;\n"
                "    out.len = n;\n"
                "    return out;\n"
                "}\n"
                "static inline char *ag_str_to_cstr(ag_str s) "
                "{ return (char *)rt_ffi_str_to_cstr(s.ptr, s.len); }\n"
                "static inline ag_slice ag_slice_from_parts(void *ptr, "
                "uint64_t len) {\n"
                "    ag_slice out;\n"
                "    out.ptr = ptr;\n"
                "    out.len = len;\n"
                "    return out;\n"
                "}\n\n");
    state = (uint8_t *)calloc(prog->ntypes == 0 ? 1u : prog->ntypes, 1u);
    mark = collect_c_abi_structs(mod, prog);
    if (state == NULL || mark == NULL) {
        free(state);
        free(mark);
        *err = "out of memory emitting header";
        buf_free(&b);
        return false;
    }
    /* Forward struct typedefs so pointer/ref/callback declarations work. */
    for (i = 0; i < mod->ntypes; i++) {
        if (mark[i] != 0u && mod->types[i].kind == (uint32_t)TY_STRUCT &&
            (size_t)i < prog->ntypes && prog->types[i].st != NULL &&
            prog->types[i].st->name.len > 0) {
            buf_str(&b, "typedef struct ");
            buf_bytes(&b, (const char *)prog->types[i].st->name.data,
                      prog->types[i].st->name.len);
            buf_str(&b, " ");
            buf_bytes(&b, (const char *)prog->types[i].st->name.data,
                      prog->types[i].st->name.len);
            buf_str(&b, ";\n");
        }
    }
    if (!emit_c_callback_typedefs(&b, mod, prog, err)) {
        free(state);
        free(mark);
        buf_free(&b);
        return false;
    }
    for (i = 0; i < mod->ntypes; i++) {
        if (mark[i] != 0u && mod->types[i].kind == (uint32_t)TY_STRUCT) {
            if (!header_emit_struct(&b, prog, mod, (TypeId)i, state, err)) {
                free(state);
                free(mark);
                buf_free(&b);
                return false;
            }
        }
    }
    if (b.len > 0 && b.data[b.len - 1u] != '\n') {
        buf_str(&b, "\n");
    }
    if (b.len > 0 && b.data[b.len - 2u] != '\n') {
        buf_str(&b, "\n");
    }
    for (i = 0; i < prog->nfuncs; i++) {
        const FunctionDecl *fn = prog->funcs[i];
        if (!fn->is_export && !fn->is_extern) {
            continue;
        }
        if (!emit_c_abi_type(&b, mod, prog, fn->ret_type_id, err)) {
            free(state);
            free(mark);
            buf_free(&b);
            return false;
        }
        buf_str(&b, " ");
        buf_bytes(&b, (const char *)fn->name.data, fn->name.len);
        buf_str(&b, "(");
        if (fn->nparams == 0) {
            buf_str(&b, "void");
        } else {
            for (ni = 0; ni < fn->nparams; ni++) {
                TypeId pt = fn->params[ni].type.resolved;
                if (ni > 0) {
                    buf_str(&b, ", ");
                }
                if (!emit_c_abi_type(&b, mod, prog, pt, err)) {
                    free(state);
                    free(mark);
                    buf_free(&b);
                    return false;
                }
                buf_str(&b, " ");
                buf_bytes(&b,
                          (const char *)fn->params[ni].name.data,
                          fn->params[ni].name.len);
            }
        }
        buf_str(&b, ");\n");
    }
    buf_str(&b, "\n#ifdef __cplusplus\n}\n#endif\n#endif\n");
    free(state);
    free(mark);
    if (b.failed) {
        *err = "out of memory emitting header";
        buf_free(&b);
        return false;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}

bool emit_c_module(const BcModule *mod, const EmitCOptions *opts,
                   char **out_data, size_t *out_len, const char **err) {
    Buf b;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (mod == NULL) {
        *err = "null module";
        return false;
    }
    buf_init(&b);
    if (!emit_module_impl(mod, opts, &b, err)) {
        buf_free(&b);
        return false;
    }
    if (b.failed) {
        buf_free(&b);
        *err = "out of memory emitting C";
        return false;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}

/* ------------------------------------------------------------------ */
/* Stable textual IR dump                                              */
/* ------------------------------------------------------------------ */

bool bc_format_ir(const BcModule *mod, char **out_data, size_t *out_len,
                  const char **err) {
    Buf b;
    uint32_t i;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (mod == NULL) {
        *err = "null module";
        return false;
    }
    buf_init(&b);
    buf_fmt(&b, "ir version %u main=%u nfuncs=%u ntypes=%u nstrings=%u nglobals=%u\n",
            (unsigned)BC_VERSION, (unsigned)mod->main_index,
            (unsigned)mod->nfuncs, (unsigned)mod->ntypes,
            (unsigned)mod->nstrings, (unsigned)mod->nglobals);
    for (i = 0; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        buf_fmt(&b, "type %u kind=%u base=%u fields=%u variants=%u\n",
                (unsigned)i, (unsigned)td->kind, (unsigned)td->base,
                (unsigned)td->nfields, (unsigned)td->nvariants);
    }
    for (i = 0; i < mod->nstrings; i++) {
        buf_fmt(&b, "string %u len=%u\n", (unsigned)i,
                (unsigned)mod->strings[i].len);
    }
    for (i = 0; i < mod->nglobals; i++) {
        buf_fmt(&b, "global %u type=%u init=%llu\n", (unsigned)i,
                (unsigned)mod->globals[i].type,
                (unsigned long long)mod->globals[i].init_bits);
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        buf_fmt(&b, "func %u name=%.*s flags=%u nparams=%u locals=%u ret=%u\n",
                (unsigned)i, (int)fn->name_len, (const char *)fn->name,
                (unsigned)fn->flags, (unsigned)fn->nparams,
                (unsigned)fn->local_count, (unsigned)fn->ret_type);
        for (pc = 0; pc < fn->local_count; pc++) {
            buf_fmt(&b, "  local %u type=%u\n", (unsigned)pc,
                    (unsigned)fn->local_types[pc]);
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            const BcInstr *ins = &fn->code[pc];
            buf_fmt(&b, "  %04u: %s %u %" PRIu64 " @%u:%u\n",
                    (unsigned)pc, bc_op_name((BcOp)ins->op),
                    (unsigned)ins->operand, ins->imm,
                    (unsigned)ins->line, (unsigned)ins->col);
        }
    }
    if (b.failed) {
        buf_free(&b);
        *err = "out of memory formatting IR";
        return false;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}
