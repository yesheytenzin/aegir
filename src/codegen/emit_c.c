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

/* ------------------------------------------------------------------ */
/* Emitting                                                             */
/* ------------------------------------------------------------------ */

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
    case BC_SLOT_REF: case BC_FIELD_REF: case BC_SLOT_RESERVE:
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

/* The lvalue of slot `ag_i`: through its typed wrapper for a scalar, directly
 * for an aggregate. */
static void emit_slot_place(Buf *b, const BcModule *mod, TypeId st,
                            const char *wrap, const char *slots, size_t stride,
                            bool read) {
    if (wrap != NULL) {
        buf_fmt(b, "((%s%s *)(%s + (size_t)ag_i * %uu))->v",
                read ? "const " : "", wrap, slots, (unsigned)stride);
        return;
    }
    buf_fmt(b, "(*(%s", read ? "const " : "");
    emit_value_type(b, mod, st);
    buf_fmt(b, " *)(%s + (size_t)ag_i * %uu))", slots, (unsigned)stride);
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

/* ------------------------------------------------------------------ */
/* Names used by one part of a split program                            */
/* ------------------------------------------------------------------ */

typedef enum CNameKind {
    CN_FN,
    CN_TYPE,
    CN_STRING,
    CN_GLOBAL,
    CN_INVOKE,
    CN_SPAWN,
    CN_FN_INVOKE,
    CN_TRAMPOLINE,
    CN_KINDS
} CNameKind;

/* A part of a split program declares only what its own text mentions, so the
 * cost of a part does not grow with the size of the whole program. The names
 * are read back from the finished text, which cannot disagree with it. */
typedef struct CNames {
    bool *used[CN_KINDS];
    uint32_t count[CN_KINDS];
    bool buf_zero;
} CNames;

static void c_names_free(CNames *n) {
    int k;
    for (k = 0; k < (int)CN_KINDS; k++) {
        free(n->used[k]);
    }
    memset(n, 0, sizeof(*n));
}

static bool c_names_init(CNames *n, const BcModule *mod) {
    int k;
    memset(n, 0, sizeof(*n));
    for (k = 0; k < (int)CN_KINDS; k++) {
        n->count[k] = mod->nfuncs;
    }
    n->count[CN_TYPE] = mod->ntypes;
    n->count[CN_FN_INVOKE] = mod->ntypes;
    n->count[CN_STRING] = mod->nstrings;
    n->count[CN_GLOBAL] = mod->nglobals;
    for (k = 0; k < (int)CN_KINDS; k++) {
        n->used[k] = (bool *)calloc(n->count[k] == 0 ? 1u : n->count[k],
                                    sizeof(bool));
        if (n->used[k] == NULL) {
            c_names_free(n);
            return false;
        }
    }
    return true;
}

/* NULL stands for a program emitted as one unit, which declares everything. */
static bool c_named(const CNames *n, CNameKind kind, uint32_t idx) {
    return n == NULL || n->used[kind][idx];
}

static bool c_ident_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void c_names_add(CNames *n, const char *name, size_t len) {
    static const struct {
        const char *prefix;
        CNameKind kind;
    } kinds[] = {
        { "ag_fn_", CN_FN },
        { "ag_ty_", CN_TYPE },
        { "ag_strtab_", CN_STRING },
        { "ag_g_", CN_GLOBAL },
        { "ag_invoke_", CN_INVOKE },
        { "ag_env_", CN_INVOKE },
        { "ag_spawn_trampoline_", CN_SPAWN },
        { "ag_spawn_args_", CN_SPAWN },
        { "ag_fninvoke_", CN_FN_INVOKE },
        { "ag_cb_trampoline_", CN_TRAMPOLINE }
    };
    size_t digits = len;
    uint64_t idx = 0;
    size_t i;
    if (len == 11u && memcmp(name, "ag_buf_zero", 11u) == 0) {
        n->buf_zero = true;
        return;
    }
    while (digits > 0 && name[digits - 1u] >= '0' && name[digits - 1u] <= '9') {
        digits--;
    }
    if (digits == len || len - digits > 10u) {
        return;
    }
    for (i = digits; i < len; i++) {
        idx = idx * 10u + (uint64_t)(name[i] - '0');
    }
    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        if (strlen(kinds[i].prefix) == digits &&
            memcmp(kinds[i].prefix, name, digits) == 0) {
            if (idx < n->count[kinds[i].kind]) {
                n->used[kinds[i].kind][idx] = true;
            }
            return;
        }
    }
}

/* Record every generated name in text[from..], outside string literals. */
static void c_names_scan(CNames *n, const Buf *text, size_t from) {
    size_t i = from;
    while (i < text->len) {
        char c = text->data[i];
        if (c == '"') {
            i++;
            while (i < text->len && text->data[i] != '"') {
                i += text->data[i] == '\\' ? 2u : 1u;
            }
            i++;
        } else if (c_ident_char(c)) {
            size_t start = i;
            while (i < text->len && c_ident_char(text->data[i])) {
                i++;
            }
            if (c == 'a' && i - start > 5u &&
                memcmp(text->data + start, "ag_", 3u) == 0) {
                c_names_add(n, text->data + start, i - start);
            }
        } else {
            i++;
        }
    }
}

static bool c_function_is_static(const EmitCOptions *opts, const bool *copied,
                                 uint32_t idx) {
    return opts == NULL || opts->emit_defs == NULL ||
           (copied != NULL && copied[idx]) ||
           (opts->emit_defs[idx] && opts->shared != NULL &&
            !opts->shared[idx]);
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

/* Emit an operand expression converted to the C ABI parameter type. */
static bool emit_c_abi_arg(Buf *b, const BcModule *mod, TypeId ty,
                           const char *arg, const char **err) {
    if (type_is_c_ptr_like(mod, ty)) {
        buf_str(b, "(");
        if (!emit_c_abi_type(b, mod, NULL, ty, err)) {
            return false;
        }
        buf_str(b, ")");
    } else if (type_is_c_fn_ptr(mod, ty)) {
        buf_fmt(b, "(ag_cbtype_%u)", (unsigned)ty);
    }
    buf_str(b, arg);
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
                                   const CNames *names, const char **err) {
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
        if (td->kind != (uint32_t)TY_FN_PTR || used[i] == 0u ||
            !c_named(names, CN_FN_INVOKE, i)) {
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
                                const CNames *names, const char **err) {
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
        if (used[i] == 0u || !c_named(names, CN_TRAMPOLINE, i)) {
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
                                 const EmitCOptions *opts, const char **err) {
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if ((fn->flags & BC_FUNC_EXPORT) == 0 ||
            !c_defined_here(mod, opts, i)) {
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
                                 const CNames *names, const char **err) {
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
        if (!used[i] || !c_named(names, CN_INVOKE, i)) {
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

/* ------------------------------------------------------------------ */
/* Function bodies                                                      */
/* ------------------------------------------------------------------ */

/* The bytecode operand stack exists only while emitting. Each stack entry is a
 * C expression without side effects or traps, so a pure instruction prints
 * nothing: it combines its operands' text. Everything else becomes a statement
 * in bytecode order, and its result is a typed temporary assigned once.
 *
 * An entry that is still pending must keep its value, so it is copied to a
 * temporary before an instruction can change what it reads: a local before
 * that local is written, memory before any instruction that may write memory.
 * At labels and jumps the entries that remain live in per-position, per-type
 * variables (ag_s<position>_<type>) that every incoming edge assigns. */

#define CV_ATOM 1u      /* cheap and stable: may be printed more than once */
#define CV_NAMED 2u     /* mentions a temporary or an ag_s variable */
#define CV_MEM 4u       /* reads memory that other instructions may write */
#define CV_SLOT 8u      /* mentions an ag_s variable */
#define CV_OWN_SLOT 16u /* is exactly the ag_s variable of its position */
#define CV_TEMP 32u     /* is exactly a temporary, which may be modified */

/* Longer expressions are split so C compilers never see deep nesting. */
#define CV_MAX_COST 16u
#define CV_MAX_TEXT 400u

#define CV_NO_STRING UINT32_MAX

typedef struct CValue {
    const char *text; /* a primary expression: postfix operators may follow */
    size_t len;
    uint64_t locals; /* locals read, as bits modulo 64 */
    TypeId type;
    uint32_t flags;
    uint32_t cost;
    uint32_t string; /* string table index of a string literal */
} CValue;

typedef struct TextChunk {
    struct TextChunk *next;
    size_t cap;
    char data[];
} TextChunk;

typedef struct CSlotVar {
    uint32_t pos;
    TypeId type;
} CSlotVar;

/* Emission state, reused for every function of a module. */
typedef struct CFn {
    const BcModule *mod;
    const BcFunction *fn;
    const FnAnalysis *an;
    const char *source_path;
    const char **err;
    bool track_frames;
    Buf body;
    CValue *stack;
    uint32_t depth;
    uint32_t stack_cap;
    TextChunk *texts;     /* expression text, recycled per function */
    TextChunk *text_cur;
    size_t text_used;
    uint32_t pc;
    uint32_t ntemps;
    bool in_scope;        /* a C block for temporaries is open */
    uint8_t *locals;      /* CL_* flags per local */
    uint32_t locals_cap;
    uint32_t *jumps_in;   /* jumps to each instruction */
    uint32_t jumps_cap;
    CSlotVar *slots;      /* ag_s variables this function needs */
    uint32_t nslots;
    uint32_t slots_cap;
    TypeId *shared_ref;   /* reference types by referent */
    TypeId *mut_ref;
    uint8_t *boxed;       /* recursive aggregates, by type */
} CFn;

#define CL_ADDRESSED 1u /* a reference or slice to the local exists */
#define CL_USED 2u
#define CL_READ 4u

static void *cfn_grow(void *items, uint32_t *cap, uint32_t need, size_t size) {
    uint32_t n = *cap == 0 ? 16u : *cap;
    size_t bytes = 0;
    void *p;
    while (n < need) {
        if (n > UINT32_MAX / 2u) {
            internal_error_fatal("C emitter table overflow");
        }
        n *= 2u;
    }
    if (util_mul_overflow((size_t)n, size, &bytes)) {
        internal_error_fatal("allocation size overflow");
    }
    p = realloc(items, bytes);
    if (p == NULL) {
        internal_error_fatal("out of memory");
    }
    *cap = n;
    return p;
}

static bool cfn_init(CFn *c, const BcModule *mod, const char *source_path,
                     bool track_frames, const char **err) {
    size_t n = mod->ntypes == 0 ? 1u : (size_t)mod->ntypes;
    uint32_t i;
    memset(c, 0, sizeof(*c));
    c->mod = mod;
    c->source_path = source_path;
    c->track_frames = track_frames;
    c->err = err;
    c->shared_ref = (TypeId *)malloc(n * sizeof(TypeId));
    c->mut_ref = (TypeId *)malloc(n * sizeof(TypeId));
    c->boxed = (uint8_t *)malloc(n);
    if (c->shared_ref == NULL || c->mut_ref == NULL || c->boxed == NULL) {
        *err = "out of memory emitting C";
        return false;
    }
    for (i = 0; i < mod->ntypes; i++) {
        c->shared_ref[i] = TID_INVALID;
        c->mut_ref[i] = TID_INVALID;
        c->boxed[i] = layout_type_is_recursive(mod, (TypeId)i) ? 1u : 0u;
    }
    for (i = mod->ntypes; i-- > 0;) {
        const BcTypeDef *td = &mod->types[i];
        if ((size_t)td->base >= (size_t)mod->ntypes) {
            continue;
        }
        if (td->kind == (uint32_t)TY_REF_SHARED) {
            c->shared_ref[td->base] = (TypeId)i;
        } else if (td->kind == (uint32_t)TY_REF_MUT) {
            c->mut_ref[td->base] = (TypeId)i;
        }
    }
    return true;
}

static void cfn_free(CFn *c) {
    TextChunk *t = c->texts;
    while (t != NULL) {
        TextChunk *next = t->next;
        free(t);
        t = next;
    }
    buf_free(&c->body);
    free(c->stack);
    free(c->locals);
    free(c->slots);
    free(c->jumps_in);
    free(c->shared_ref);
    free(c->mut_ref);
    free(c->boxed);
}

static bool cfn_fail(CFn *c, const char *msg) {
    *c->err = msg;
    return false;
}

/* Room for `len` bytes and a terminator that lives until the function ends. */
static char *text_reserve(CFn *c, size_t len) {
    while (c->text_cur == NULL || c->text_cur->cap - c->text_used <= len) {
        TextChunk *next = c->text_cur == NULL ? c->texts : c->text_cur->next;
        if (next == NULL) {
            size_t cap = len >= 65536u ? len + 1u : 65536u;
            size_t bytes = 0;
            if (util_add_overflow(sizeof(TextChunk), cap, &bytes)) {
                internal_error_fatal("allocation size overflow");
            }
            next = (TextChunk *)malloc(bytes);
            if (next == NULL) {
                internal_error_fatal("out of memory");
            }
            next->next = NULL;
            next->cap = cap;
            if (c->text_cur == NULL) {
                c->texts = next;
            } else {
                c->text_cur->next = next;
            }
        }
        c->text_cur = next;
        c->text_used = 0;
    }
    return c->text_cur->data + c->text_used;
}

static const char *text_vfmt(CFn *c, size_t *out_len, const char *fmt,
                             va_list ap) AEGIR_PRINTF_FMT(3, 0);
static const char *text_vfmt(CFn *c, size_t *out_len, const char *fmt,
                             va_list ap) {
    va_list copy;
    char *p = text_reserve(c, 128u);
    size_t room = c->text_cur->cap - c->text_used;
    int n;
    va_copy(copy, ap);
    n = vsnprintf(p, room, fmt, copy);
    va_end(copy);
    if (n < 0) {
        internal_error_fatal("C expression formatting failed");
    }
    if ((size_t)n >= room) {
        p = text_reserve(c, (size_t)n);
        (void)vsnprintf(p, (size_t)n + 1u, fmt, ap);
    }
    c->text_used += (size_t)n + 1u;
    *out_len = (size_t)n;
    return p;
}

static const char *text_fmt(CFn *c, const char *fmt, ...)
    AEGIR_PRINTF_FMT(2, 3);
static const char *text_fmt(CFn *c, const char *fmt, ...) {
    va_list ap;
    size_t len = 0;
    const char *p;
    va_start(ap, fmt);
    p = text_vfmt(c, &len, fmt, ap);
    va_end(ap);
    return p;
}

/* The C type of a stack value. */
static const char *type_text(CFn *c, TypeId id) {
    Buf tmp;
    const char *p;
    TypeKind k = bc_kind_of(c->mod, id);
    switch (k) {
    case TY_BOOL: return "bool";
    case TY_I32: return "int32_t";
    case TY_I64: return "int64_t";
    case TY_U32: return "uint32_t";
    case TY_U64: return "uint64_t";
    case TY_F32: return "float";
    case TY_F64: return "double";
    case TY_STR: return "ag_str";
    default: break;
    }
    buf_init(&tmp);
    emit_value_type(&tmp, c->mod, id);
    if (tmp.data == NULL) {
        internal_error_fatal("out of memory");
    }
    p = text_fmt(c, "%s", tmp.data);
    buf_free(&tmp);
    return p;
}

/* Names the variables that hold values of one representation. */
static const char *type_suffix(CFn *c, TypeId id) {
    switch (bc_kind_of(c->mod, id)) {
    case TY_BOOL: return "b";
    case TY_I32: return "i32";
    case TY_I64: return "i64";
    case TY_U32: return "u32";
    case TY_U64: return "u64";
    case TY_F32: return "f32";
    case TY_F64: return "f64";
    case TY_STR: return "str";
    case TY_CHAN: return "chan";
    case TY_MUTEX: return "mutex";
    case TY_ATOMIC: return "atomic";
    case TY_THREAD: return "thread";
    case TY_BUF: return "buf";
    case TY_FN: return "c_fn";
    case TY_FN_PTR: return "fn";
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT: return "slice";
    case TY_STRUCT:
    case TY_ENUM:
    case TY_ARRAY: return text_fmt(c, "a%u", (unsigned)id);
    default: return "ptr";
    }
}

static bool type_is_agg(const CFn *c, TypeId id) {
    TypeKind k = bc_kind_of(c->mod, id);
    return k == TY_STRUCT || k == TY_ENUM || k == TY_ARRAY;
}

static bool type_is_boxed(const CFn *c, TypeId id) {
    return (size_t)id < (size_t)c->mod->ntypes && c->boxed[id] != 0u;
}

/* Reading a local: any later write to it must first save pending readers. */
static CValue local_value(CFn *c, uint32_t local) {
    CValue v;
    bool addressed = (c->locals[local] & CL_ADDRESSED) != 0;
    memset(&v, 0, sizeof(v));
    c->locals[local] |= CL_USED | CL_READ;
    v.text = text_fmt(c, "ag_l%u", (unsigned)local);
    v.len = strlen(v.text);
    v.type = c->fn->local_types[local];
    v.locals = UINT64_C(1) << (local & 63u);
    v.flags = addressed ? CV_MEM : CV_ATOM;
    v.string = CV_NO_STRING;
    return v;
}

static void push_value(CFn *c, CValue v) {
    if (c->depth >= c->stack_cap) {
        c->stack = (CValue *)cfn_grow(c->stack, &c->stack_cap, c->depth + 1u,
                                      sizeof(CValue));
    }
    c->stack[c->depth++] = v;
}

/* Temporaries live in one C block per stretch of code with a non-empty operand
 * stack, so their stack frame space can be shared between statements. */
static uint32_t new_temp(CFn *c) {
    if (!c->in_scope) {
        buf_str(&c->body, "    {\n");
        c->in_scope = true;
    }
    return c->ntemps++;
}

static CValue temp_value(CFn *c, uint32_t temp, TypeId type) {
    CValue v;
    memset(&v, 0, sizeof(v));
    v.text = text_fmt(c, "ag_t%u", (unsigned)temp);
    v.len = strlen(v.text);
    v.type = type;
    v.flags = CV_ATOM | CV_NAMED | CV_TEMP;
    v.string = CV_NO_STRING;
    return v;
}

/* Evaluate a pending entry now. */
static void save_value(CFn *c, uint32_t at) {
    CValue v = c->stack[at];
    uint32_t t = new_temp(c);
    buf_fmt(&c->body, "    %s ag_t%u = ", type_text(c, v.type), (unsigned)t);
    buf_bytes(&c->body, v.text, v.len);
    buf_str(&c->body, ";\n");
    c->stack[at] = temp_value(c, t, v.type);
}

/* Operand text that may be printed several times. */
static const char *atom(CFn *c, uint32_t at) {
    if ((c->stack[at].flags & CV_ATOM) == 0) {
        save_value(c, at);
    }
    return c->stack[at].text;
}

/* Operand as an object whose address may be passed on. */
static const char *temp_operand(CFn *c, uint32_t at) {
    if ((c->stack[at].flags & CV_TEMP) == 0) {
        save_value(c, at);
    }
    return c->stack[at].text;
}

static const char *operand(const CFn *c, uint32_t at) {
    return c->stack[at].text;
}

/* A string operand as the two arguments "ptr, len". */
static const char *string_args(CFn *c, uint32_t at) {
    const char *t;
    if (c->stack[at].string != CV_NO_STRING) {
        return text_fmt(c, "ag_strtab_%u, UINT32_C(%u)",
                        (unsigned)c->stack[at].string,
                        (unsigned)c->mod->strings[c->stack[at].string].len);
    }
    t = atom(c, at);
    return text_fmt(c, "%s.ptr, %s.len", t, t);
}

/* The current instruction may write memory: evaluate the entries below `base`
 * that read it. The instruction's own operands are read before its effect. */
static void before_memory_write(CFn *c, uint32_t base) {
    uint32_t i;
    for (i = 0; i < base; i++) {
        if ((c->stack[i].flags & CV_MEM) != 0) {
            save_value(c, i);
        }
    }
}

static void before_local_write(CFn *c, uint32_t base, uint32_t local) {
    uint64_t bit = UINT64_C(1) << (local & 63u);
    uint32_t i;
    c->locals[local] |= CL_USED;
    if ((c->locals[local] & CL_ADDRESSED) != 0) {
        before_memory_write(c, base);
    }
    for (i = 0; i < base; i++) {
        if ((c->stack[i].locals & bit) != 0) {
            save_value(c, i);
        }
    }
}

/* Replace the entries from `base` up by an expression built from them. */
static void push_text(CFn *c, uint32_t base, TypeId type, uint32_t flags,
                      const char *text, size_t len) {
    CValue v;
    uint32_t i;
    memset(&v, 0, sizeof(v));
    v.text = text;
    v.len = len;
    v.type = type;
    v.string = CV_NO_STRING;
    v.cost = 1u;
    for (i = base; i < c->depth; i++) {
        const CValue *o = &c->stack[i];
        flags |= o->flags & (CV_NAMED | CV_MEM | CV_SLOT);
        v.locals |= o->locals;
        v.cost += o->cost;
    }
    if ((flags & CV_MEM) != 0) {
        flags &= ~CV_ATOM;
    }
    v.flags = flags;
    c->depth = base;
    push_value(c, v);
    if (v.cost > CV_MAX_COST || v.len > CV_MAX_TEXT) {
        save_value(c, base);
    }
}

static void push_expr(CFn *c, uint32_t base, TypeId type, uint32_t flags,
                      const char *fmt, ...) AEGIR_PRINTF_FMT(5, 6);
static void push_expr(CFn *c, uint32_t base, TypeId type, uint32_t flags,
                      const char *fmt, ...) {
    va_list ap;
    size_t len = 0;
    const char *text;
    va_start(ap, fmt);
    text = text_vfmt(c, &len, fmt, ap);
    va_end(ap);
    push_text(c, base, type, flags, text, len);
}

/* Replace the entries from `base` up by the result of an expression that must
 * be evaluated now, because it can trap or has effects. */
static void push_now_text(CFn *c, uint32_t base, TypeId type,
                          const char *text) {
    uint32_t next = c->pc + 1u;
    c->depth = base;
    if (next < c->fn->code_len && c->an->reachable[next] &&
        c->jumps_in[next] == 0 &&
        c->fn->code[next].op == (uint8_t)BC_STORE) {
        /* Assign the local directly. */
        uint32_t local = c->fn->code[next].operand;
        before_local_write(c, base, local);
        buf_fmt(&c->body, "    ag_l%u = ", (unsigned)local);
        c->pc = next;
    } else {
        uint32_t t = new_temp(c);
        buf_fmt(&c->body, "    %s ag_t%u = ", type_text(c, type),
                (unsigned)t);
        push_value(c, temp_value(c, t, type));
    }
    buf_str(&c->body, text);
    buf_str(&c->body, ";\n");
}

static void push_now(CFn *c, uint32_t base, TypeId type, const char *fmt, ...)
    AEGIR_PRINTF_FMT(4, 5);
static void push_now(CFn *c, uint32_t base, TypeId type, const char *fmt,
                     ...) {
    va_list ap;
    size_t len = 0;
    const char *text;
    va_start(ap, fmt);
    text = text_vfmt(c, &len, fmt, ap);
    va_end(ap);
    push_now_text(c, base, type, text);
}

/* Declare a temporary that the following statements assign. The operands from
 * `base` up stay readable as text; the caller must not touch their entries. */
static uint32_t push_declared(CFn *c, uint32_t base, TypeId type) {
    uint32_t t = new_temp(c);
    buf_fmt(&c->body, "    %s ag_t%u;\n", type_text(c, type), (unsigned)t);
    c->depth = base;
    push_value(c, temp_value(c, t, type));
    return t;
}

static void need_slot_var(CFn *c, uint32_t pos, TypeId type,
                          const char *suffix) {
    uint32_t i;
    for (i = 0; i < c->nslots; i++) {
        if (c->slots[i].pos == pos &&
            (c->slots[i].type == type ||
             strcmp(type_suffix(c, c->slots[i].type), suffix) == 0)) {
            return;
        }
    }
    if (c->nslots >= c->slots_cap) {
        c->slots = (CSlotVar *)cfn_grow(c->slots, &c->slots_cap,
                                        c->nslots + 1u, sizeof(CSlotVar));
    }
    c->slots[c->nslots].pos = pos;
    c->slots[c->nslots].type = type;
    c->nslots++;
}

static CValue slot_value(CFn *c, uint32_t pos, TypeId type) {
    CValue v;
    const char *suffix = type_suffix(c, type);
    memset(&v, 0, sizeof(v));
    need_slot_var(c, pos, type, suffix);
    v.text = text_fmt(c, "ag_s%u_%s", (unsigned)pos, suffix);
    v.len = strlen(v.text);
    v.type = type;
    v.flags = CV_ATOM | CV_NAMED | CV_SLOT | CV_OWN_SLOT;
    v.string = CV_NO_STRING;
    return v;
}

/* Move every entry to the variable of its position before an edge to a label.
 * Entries that read some other position's variable are saved first. */
static void settle_stack(CFn *c) {
    uint32_t i;
    for (i = 0; i < c->depth; i++) {
        uint32_t f = c->stack[i].flags;
        if ((f & CV_SLOT) != 0 && (f & CV_OWN_SLOT) == 0) {
            save_value(c, i);
        }
    }
    for (i = 0; i < c->depth; i++) {
        CValue v = c->stack[i];
        CValue slot;
        if ((v.flags & CV_OWN_SLOT) != 0) {
            continue;
        }
        slot = slot_value(c, i, v.type);
        buf_fmt(&c->body, "    %s = %s;\n", slot.text, v.text);
        c->stack[i] = slot;
    }
}

static void close_scope(CFn *c) {
    if (c->in_scope) {
        buf_str(&c->body, "    }\n");
        c->in_scope = false;
    }
}

static const char *int_text(CFn *c, TypeId type, uint64_t bits) {
    switch (bc_kind_of(c->mod, type)) {
    case TY_I32: {
        int64_t v = bits_to_i64((uint64_t)(uint32_t)bits);
        if (v > INT32_MAX) {
            v -= (int64_t)UINT32_MAX + 1;
        }
        if (v == INT32_MIN) {
            return "INT32_MIN";
        }
        return v < 0 ? text_fmt(c, "(%" PRId64 ")", v)
                     : text_fmt(c, "%" PRId64, v);
    }
    case TY_I64: {
        int64_t v = bits_to_i64(bits);
        if (v == INT64_MIN) {
            return "INT64_MIN";
        }
        return v < 0 ? text_fmt(c, "(-INT64_C(%" PRId64 "))", -v)
                     : text_fmt(c, "INT64_C(%" PRId64 ")", v);
    }
    case TY_U32:
        return text_fmt(c, "UINT32_C(%" PRIu32 ")", (uint32_t)bits);
    default:
        return text_fmt(c, "UINT64_C(%" PRIu64 ")", bits);
    }
}

static void push_const(CFn *c, TypeId type, const char *text) {
    push_text(c, c->depth, type, CV_ATOM, text, strlen(text));
    c->stack[c->depth - 1u].cost = 0;
}

/* The zero value of a type, as emitted for uninitialized storage. */
static const char *zero_text(CFn *c, TypeId type) {
    switch (bc_kind_of(c->mod, type)) {
    case TY_BOOL: return "false";
    case TY_I32: return "0";
    case TY_I64: return "INT64_C(0)";
    case TY_U32: return "0u";
    case TY_U64: return "UINT64_C(0)";
    case TY_F32: return "0.0f";
    case TY_F64: return "0.0";
    case TY_STR: return "((ag_str){ NULL, 0u })";
    case TY_FN: return "((ag_fn){ NULL, NULL })";
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT: return "((ag_slice){ NULL, 0u })";
    case TY_STRUCT:
    case TY_ENUM:
    case TY_ARRAY:
        return text_fmt(c, "((ag_ty_%u){0})", (unsigned)type);
    default: return "NULL";
    }
}

/* The bits of a scalar as uint64_t, as the atomic runtime calls take them. */
static const char *scalar_bits(CFn *c, uint32_t at) {
    switch (bc_kind_of(c->mod, c->stack[at].type)) {
    case TY_I32:
        return text_fmt(c, "(uint64_t)(uint32_t)%s", operand(c, at));
    default:
        return text_fmt(c, "(uint64_t)%s", operand(c, at));
    }
}

static void push_scalar_from_bits(CFn *c, uint32_t base, TypeId type,
                                  const char *bits) {
    TypeKind k = bc_kind_of(c->mod, type);
    if (k == TY_BOOL) {
        push_now(c, base, type, "%s != 0u", bits);
    } else if (k == TY_U64) {
        push_now(c, base, type, "%s", bits);
    } else {
        push_now(c, base, type, "(%s)%s", type_text(c, type), bits);
    }
}

/* Comma-separated operand texts from `base` up. */
static const char *operand_list(CFn *c, uint32_t base, uint32_t count) {
    Buf tmp;
    uint32_t k;
    const char *p;
    if (count == 0) {
        return "";
    }
    if (count == 1u) {
        return operand(c, base);
    }
    buf_init(&tmp);
    for (k = 0; k < count; k++) {
        buf_str(&tmp, k == 0 ? "" : ", ");
        buf_bytes(&tmp, c->stack[base + k].text, c->stack[base + k].len);
    }
    if (tmp.failed || tmp.data == NULL) {
        internal_error_fatal("out of memory");
    }
    p = text_fmt(c, "%s", tmp.data);
    buf_free(&tmp);
    return p;
}

static bool emit_call(CFn *c, const BcInstr *ins) {
    const BcModule *mod = c->mod;
    const BcFunction *callee = &mod->funcs[ins->operand];
    bool is_extern = (callee->flags & BC_FUNC_EXTERN) != 0;
    uint32_t base = c->depth - callee->nparams;
    const char *text;
    uint32_t k;
    Buf call;
    buf_init(&call);
    if (is_extern && callee->ret_type != TID_VOID) {
        if (type_is_c_ptr_like(mod, callee->ret_type)) {
            buf_str(&call, "(void *)(uintptr_t)");
        } else if (type_is_c_fn_ptr(mod, callee->ret_type)) {
            buf_str(&call, "(ag_generic_fn)");
        }
    }
    emit_fn_name(&call, callee, ins->operand);
    buf_str(&call, "(");
    for (k = 0; k < callee->nparams; k++) {
        TypeId pt = callee->local_types[k];
        const char *arg = operand(c, base + k);
        if (k > 0) {
            buf_str(&call, ", ");
        }
        if (is_extern) {
            if (!emit_c_abi_arg(&call, mod, pt, arg, c->err)) {
                buf_free(&call);
                return false;
            }
        } else if (is_ref_kind(mod, pt)) {
            buf_str(&call, "(");
            emit_base_type(&call, mod, mod->types[pt].base);
            buf_fmt(&call, " *)%s", arg);
        } else {
            buf_str(&call, arg);
        }
    }
    buf_str(&call, ")");
    if (call.failed || call.data == NULL) {
        buf_free(&call);
        return cfn_fail(c, "out of memory emitting C");
    }
    text = text_fmt(c, "%s", call.data);
    buf_free(&call);
    before_memory_write(c, base);
    if (callee->ret_type == TID_VOID) {
        buf_fmt(&c->body, "    %s;\n", text);
        c->depth = base;
    } else {
        push_now_text(c, base, callee->ret_type, text);
    }
    return true;
}

static bool emit_builtin(CFn *c, const BcInstr *ins) {
    const BcModule *mod = c->mod;
    Buf *b = &c->body;
    uint32_t np = 0;
    TypeId rty = TID_VOID;
    uint32_t base;
    TypeId h;
    TypeId t;
    int order;
    unsigned width = 0;
    if (!bc_builtin_shape(mod, ins->operand, ins->imm, &np, &rty)) {
        return cfn_fail(c, "invalid builtin shape in C emitter");
    }
    base = c->depth - np;
    h = (TypeId)BC_BUILTIN_IMM_H(ins->imm);
    t = bc_builtin_is_generic_shape(ins->operand) &&
                ins->operand != (uint32_t)BI_ATOMIC_FENCE_ORD
            ? bc_handle_payload(mod, h) : TID_INVALID;
    order = 4;
    switch ((BuiltinId)ins->operand) {
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
    case BI_ATOMIC_FENCE_ORD:
        order = (int)BC_BUILTIN_IMM_AUX(ins->imm);
        break;
    default:
        break;
    }
    switch ((BuiltinId)ins->operand) {
    case BI_ATOMIC_CREATE:
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_CAS_ORD:
        width = emit_atomic_width(t);
        if (width == 0u) {
            return cfn_fail(c, "invalid atomic payload type");
        }
        break;
    default:
        break;
    }
    switch ((BuiltinId)ins->operand) {
    case BI_STR_LEN:
    case BI_STR_BYTE:
    case BI_STR_SLICE:
    case BI_STR_CONCAT:
    case BI_STR_EQ:
        break;
    default:
        before_memory_write(c, base);
        break;
    }
    switch ((BuiltinId)ins->operand) {
    /* Calls that take their operands as they are and return nothing. */
    case BI_PRINT_I32:
        buf_fmt(b, "    rt_print_i32(%s);\n", operand(c, base));
        break;
    case BI_PRINT_I64:
        buf_fmt(b, "    rt_print_i64(%s);\n", operand(c, base));
        break;
    case BI_PRINT_U32:
        buf_fmt(b, "    rt_print_u32(%s);\n", operand(c, base));
        break;
    case BI_PRINT_U64:
        buf_fmt(b, "    rt_print_u64(%s);\n", operand(c, base));
        break;
    case BI_PRINT_F32:
        buf_fmt(b, "    rt_print_f32(%s);\n", operand(c, base));
        break;
    case BI_PRINT_F64:
        buf_fmt(b, "    rt_print_f64(%s);\n", operand(c, base));
        break;
    case BI_PRINT_STR: {
        const char *s = string_args(c, base);
        buf_fmt(b, "    rt_print_str(%s);\n", s);
        break;
    }
    case BI_PRINT_BOOL:
        buf_fmt(b, "    rt_print_bool(%s);\n", operand(c, base));
        break;
    case BI_PRINT_NL:
        buf_str(b, "    rt_print_nl();\n");
        break;
    case BI_CHAN_CLOSE:
        buf_fmt(b, "    rt_chan_close(%s);\n", operand(c, base));
        break;
    case BI_MUTEX_LOCK:
        buf_fmt(b, "    rt_mutex_lock(%s);\n", operand(c, base));
        break;
    case BI_MUTEX_UNLOCK:
        buf_fmt(b, "    rt_mutex_unlock(%s);\n", operand(c, base));
        break;
    case BI_MUTEX_GET:
        buf_fmt(b, "    rt_mutex_get(%s);\n", operand_list(c, base, 2u));
        break;
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_STORE_ORD: {
        const char *v = scalar_bits(c, base + 1u);
        buf_fmt(b, "    rt_atomic_store_inl(%s, %s, %d, %uu);\n",
                operand(c, base), v, order, width);
        break;
    }
    case BI_ATOMIC_FENCE_ORD:
        buf_fmt(b, "    rt_atomic_fence_ord(%d);\n", order);
        break;
    case BI_ATOMIC_WAKE_ONE:
        buf_fmt(b, "    rt_atomic_wake_one(%s);\n", operand(c, base));
        break;
    case BI_ATOMIC_WAKE_ALL:
        buf_fmt(b, "    rt_atomic_wake_all(%s);\n", operand(c, base));
        break;
    case BI_JOIN:
    case BI_AWAIT:
        buf_fmt(b, "    rt_thread_join(%s);\n", operand(c, base));
        break;
    case BI_DETACH:
        buf_fmt(b, "    rt_thread_detach(%s);\n", operand(c, base));
        break;
    case BI_TASK_SET_WORKERS:
        buf_fmt(b, "    rt_task_set_workers(%s);\n", operand(c, base));
        break;
    case BI_THREAD_YIELD:
        buf_str(b, "    rt_thread_yield();\n");
        break;
    case BI_RAW_FREE:
        buf_fmt(b, "    rt_raw_free(%s);\n", operand(c, base));
        break;
    case BI_PTR_ATOMIC_STORE:
        buf_fmt(b, "    rt_ptr_atomic_store(%s);\n",
                operand_list(c, base, 2u));
        break;
    case BI_THREAD_ALLOC_SETUP:
        buf_str(b, "    rt_thread_allocator_enable();\n");
        break;
    case BI_THREAD_ALLOC_RESET:
        buf_str(b, "    rt_thread_allocator_reset();\n");
        break;
    case BI_ASSERT:
        buf_fmt(b, "    rt_assert(%s);\n", operand(c, base));
        break;
    case BI_BUF_RESERVE:
        buf_fmt(b, "    rt_buf_reserve(%s);\n", operand_list(c, base, 2u));
        break;
    case BI_BUF_FREE:
        buf_fmt(b, "    %s(%s);\n",
                ins->imm != 0 ? "rt_buf_release" : "rt_buf_free",
                operand(c, base));
        break;
    case BI_EPRINT_STR: {
        if (c->stack[base].string != CV_NO_STRING) {
            buf_fmt(b, "    (void)rt_write_stderr(%s);\n", string_args(c, base));
        } else {
            const char *s = atom(c, base);
            buf_fmt(b,
                    "    (void)rt_write_stderr(%s.ptr, (size_t)(%s.len & RT_STR_LEN_MASK));\n",
                    s, s);
        }
        break;
    }
    case BI_EPRINT_NL:
        buf_str(b, "    (void)rt_write_stderr(\"\\n\", 1);\n");
        break;

    /* Calls that return a scalar or a handle. */
    case BI_CHAN_CREATE: {
        uint32_t esize = 0;
        if (!emit_type_size(mod, t, &esize)) {
            return cfn_fail(c, "invalid channel payload layout");
        }
        push_now(c, base, rty, "rt_chan_create_typed(%s, %uu)",
                 operand(c, base), (unsigned)esize);
        return true;
    }
    case BI_CHAN_SEND:
    case BI_CHAN_TRY_SEND: {
        const char *v = temp_operand(c, base + 1u);
        push_now(c, base, rty, "%s(%s, &%s)",
                 ins->operand == (uint32_t)BI_CHAN_SEND
                     ? "rt_chan_send_bytes" : "rt_chan_try_send_bytes",
                 operand(c, base), v);
        return true;
    }
    case BI_CHAN_RECV:
        push_now(c, base, rty, "rt_chan_recv_bytes(%s)",
                 operand_list(c, base, 2u));
        return true;
    case BI_CHAN_TRY_RECV:
        push_now(c, base, rty, "rt_chan_try_recv_bytes(%s)",
                 operand_list(c, base, 2u));
        return true;
    case BI_CHAN_IS_CLOSED:
        push_now(c, base, rty, "rt_chan_is_closed(%s)", operand(c, base));
        return true;
    case BI_MUTEX_CREATE:
        if (h == (TypeId)TID_MUTEX) {
            push_now(c, base, rty, "rt_mutex_create()");
        } else {
            uint32_t psize = 0;
            const char *v;
            if (!emit_type_size(mod, t, &psize)) {
                return cfn_fail(c, "invalid mutex payload layout");
            }
            v = temp_operand(c, base);
            push_now(c, base, rty, "rt_mutex_create_payload(%uu, &%s)",
                     (unsigned)psize, v);
        }
        return true;
    case BI_MUTEX_SWAP: {
        const char *v = temp_operand(c, base + 1u);
        const char *m = operand(c, base);
        uint32_t out = push_declared(c, base, t);
        buf_fmt(b, "    rt_mutex_swap(%s, &%s, &ag_t%u);\n", m, v,
                (unsigned)out);
        return true;
    }
    case BI_ATOMIC_CREATE:
        push_now(c, base, rty, "rt_atomic_create_typed(%s, %uu)",
                 scalar_bits(c, base), width);
        return true;
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_LOAD_ORD:
        push_scalar_from_bits(
            c, base, t, text_fmt(c, "rt_atomic_load_inl(%s, %d, %uu)",
                                 operand(c, base), order, width));
        return true;
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_ADD_ORD:
        push_scalar_from_bits(
            c, base, t,
            text_fmt(c, "rt_atomic_add_inl(%s, %s, %d, %uu)",
                     operand(c, base), scalar_bits(c, base + 1u), order,
                     width));
        return true;
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_CAS_ORD:
        push_scalar_from_bits(
            c, base, t,
            text_fmt(c, "rt_atomic_cas_inl(%s, %s, %s, %d, %uu)",
                     operand(c, base), scalar_bits(c, base + 1u),
                     scalar_bits(c, base + 2u), order, width));
        return true;
    case BI_ATOMIC_WAIT:
        push_now(c, base, rty, "rt_atomic_wait(%s, %s, %s)",
                 operand(c, base), scalar_bits(c, base + 1u),
                 operand(c, base + 2u));
        return true;
    case BI_TASK_CANCEL:
        push_now(c, base, rty, "rt_task_cancel(*(RtThread **)%s)",
                 operand(c, base));
        return true;
    case BI_TASK_CANCELLED:
        push_now(c, base, rty, "rt_task_cancelled()");
        return true;
    case BI_TASK_SLEEP_MS:
        push_now(c, base, rty, "rt_task_sleep_ms(%s)", operand(c, base));
        return true;
    case BI_TASK_AWAIT_TIMEOUT:
        push_now(c, base, rty, "rt_task_await_timeout(*(RtThread **)%s, %s)",
                 operand(c, base), operand(c, base + 1u));
        return true;
    case BI_CLOCK_NOW_MS:
        push_now(c, base, rty, "rt_clock_now_ms()");
        return true;
    case BI_TIMER_AFTER:
        push_now(c, base, rty, "rt_timer_after(%s)", operand(c, base));
        return true;
    case BI_TIMER_EXPIRED:
        push_now(c, base, rty, "rt_timer_expired(%s)", operand(c, base));
        return true;
    case BI_TIMER_REMAINING_MS:
        push_now(c, base, rty, "rt_timer_remaining_ms(%s)",
                 operand(c, base));
        return true;
    case BI_TIMER_WAIT:
        push_now(c, base, rty, "rt_timer_wait(%s)", operand(c, base));
        return true;
    case BI_RAW_ALLOC:
        push_now(c, base, rty, "rt_raw_alloc(%s)", operand(c, base));
        return true;
    case BI_PTR_ADDR:
        push_now(c, base, rty, "rt_ptr_addr(%s)", operand(c, base));
        return true;
    case BI_PTR_FROM_ADDR:
        push_now(c, base, rty, "rt_ptr_from_addr(%s)", operand(c, base));
        return true;
    case BI_PTR_ATOMIC_LOAD:
        push_now(c, base, rty, "rt_ptr_atomic_load(%s)", operand(c, base));
        return true;
    case BI_PTR_ATOMIC_CAS:
        push_now(c, base, rty, "rt_ptr_atomic_cas(%s)",
                 operand_list(c, base, 3u));
        return true;
    case BI_PTR_ATOMIC_ADD:
        push_now(c, base, rty, "rt_ptr_atomic_add(%s)",
                 operand_list(c, base, 2u));
        return true;
    case BI_THREAD_ALLOC_ACTIVE:
        push_now(c, base, rty, "rt_thread_allocator_active()");
        return true;
    case BI_THREAD_ALLOC_COUNT:
        push_now(c, base, rty, "(int64_t)rt_thread_alloc_count()");
        return true;
    case BI_THREAD_ALLOC_BYTES:
        push_now(c, base, rty, "(int64_t)rt_thread_alloc_bytes()");
        return true;
    case BI_STR_LEN: {
        const char *s = string_args(c, base);
        push_now(c, base, rty, "rt_str_len_fast(%s)", s);
        return true;
    }
    case BI_STR_BYTE: {
        const char *s = string_args(c, base);
        push_now(c, base, rty, "rt_str_byte_fast(%s, %s)", s,
                 operand(c, base + 1u));
        return true;
    }
    case BI_STR_EQ: {
        const char *l = string_args(c, base);
        const char *r = string_args(c, base + 1u);
        push_now(c, base, rty, "rt_str_eq(%s, %s)", l, r);
        return true;
    }
    case BI_BUF_NEW:
        push_now(c, base, rty, "rt_buf_new()");
        return true;
    case BI_FS_WRITE_FILE: {
        const char *l = string_args(c, base);
        const char *r = string_args(c, base + 1u);
        push_now(c, base, rty, "rt_fs_write_file(%s, %s)", l, r);
        return true;
    }
    case BI_FS_EXISTS: {
        const char *s = string_args(c, base);
        push_now(c, base, rty, "rt_fs_exists(%s)", s);
        return true;
    }
    case BI_ARG_COUNT:
        push_now(c, base, rty, "rt_arg_count()");
        return true;

    /* Calls that return a string through pointers. */
    case BI_STR_SLICE: {
        const char *s = string_args(c, base);
        const char *lo = operand(c, base + 1u);
        const char *hi = operand(c, base + 2u);
        uint32_t out = push_declared(c, base, rty);
        buf_fmt(b, "    rt_str_slice(%s, %s, %s, &ag_t%u.ptr, &ag_t%u.len);\n",
                s, lo, hi, (unsigned)out, (unsigned)out);
        return true;
    }
    case BI_STR_CONCAT: {
        const char *l = string_args(c, base);
        const char *r = string_args(c, base + 1u);
        uint32_t out = push_declared(c, base, rty);
        buf_fmt(b, "    rt_str_concat(%s, %s, &ag_t%u.ptr, &ag_t%u.len);\n",
                l, r, (unsigned)out, (unsigned)out);
        return true;
    }
    case BI_ARG_AT: {
        const char *n = operand(c, base);
        uint32_t out = push_declared(c, base, rty);
        buf_fmt(b, "    rt_arg_at(%s, &ag_t%u.ptr, &ag_t%u.len);\n", n,
                (unsigned)out, (unsigned)out);
        return true;
    }
    case BI_FS_READ_FILE: {
        const char *s = string_args(c, base);
        const char *dst = operand(c, base + 1u);
        uint32_t out = push_declared(c, base, rty);
        buf_fmt(b, "    { const uint8_t *ag_p = NULL; uint32_t ag_n = 0; ag_t%u = rt_fs_read_file(%s, &ag_p, &ag_n); if (ag_t%u) *(ag_str *)%s = (ag_str){ ag_p, ag_n }; }\n",
                (unsigned)out, s, (unsigned)out, dst);
        return true;
    }
    case BI_SLOT_LOAD:
    case BI_SLOT_STORE:
    case BI_SLOT_GET_OPT:
    case BI_SLOT_TRY_PUSH:
        return cfn_fail(c, "slot intrinsics must be lowered to slot ops");
    case BI_COUNT:
    default:
        return cfn_fail(c, "unknown builtin in C emitter");
    }
    c->depth = base;
    return true;
}

static bool emit_cast(CFn *c, const BcInstr *ins) {
    uint32_t at = c->depth - 1u;
    TypeId dst = (TypeId)ins->operand;
    TypeKind sk;
    TypeKind dk;
    const char *x = operand(c, at);
    if ((size_t)dst >= c->mod->ntypes ||
        (size_t)c->stack[at].type >= c->mod->ntypes) {
        return cfn_fail(c, "invalid cast types in C emitter");
    }
    sk = bc_kind_of(c->mod, c->stack[at].type);
    dk = bc_kind_of(c->mod, dst);
    if (typekind_is_shared_reborrow(sk, dk)) {
        c->stack[at].type = dst; /* same view, narrower permission */
        return true;
    }
    if (dk == TY_PTR || dk == TY_PTR_MUT) {
        if (sk == TY_SLICE_SHARED || sk == TY_SLICE_MUT) {
            push_expr(c, at, dst, c->stack[at].flags & CV_ATOM, "%s.ptr", x);
        } else if (sk == TY_REF_SHARED || sk == TY_REF_MUT || sk == TY_PTR ||
                   sk == TY_PTR_MUT) {
            c->stack[at].type = dst; /* same representation */
        } else {
            return cfn_fail(c, "invalid pointer cast source in C emitter");
        }
        return true;
    }
    if (dk != TY_I32 && dk != TY_I64 && dk != TY_U32 && dk != TY_U64 &&
        dk != TY_F32 && dk != TY_F64) {
        return cfn_fail(c, "invalid cast target in C emitter");
    }
    if (sk == TY_F32 || sk == TY_F64) {
        if (dk == sk) {
            return true;
        }
        if (dk == TY_F32) {
            push_expr(c, at, dst, 0, "rt_f32_from_f64(%s)", x);
        } else if (dk == TY_F64) {
            push_expr(c, at, dst, 0, "rt_f64_from_f32(%s)", x);
        } else {
            push_expr(c, at, dst, 0, "rt_%s_to_%s(%s)",
                      sk == TY_F32 ? "f32" : "f64", type_suffix(c, dst), x);
        }
        return true;
    }
    if (sk != TY_BOOL && sk != TY_I32 && sk != TY_I64 && sk != TY_U32 &&
        sk != TY_U64) {
        return cfn_fail(c, "invalid cast source in C emitter");
    }
    if (dk == TY_F32 || dk == TY_F64) {
        push_expr(c, at, dst, 0, "rt_%s_from_%s(%s)",
                  dk == TY_F32 ? "f32" : "f64",
                  sk == TY_I32 || sk == TY_I64 ? "i64" : "u64", x);
        return true;
    }
    push_expr(c, at, dst, 0, "((%s)%s)", type_text(c, dst), x);
    return true;
}

/* A new struct, enum or closure environment value on the heap. */
static bool emit_new_boxed(CFn *c, TypeId type, uint32_t base,
                           const char *member, uint32_t count, uint32_t tag) {
    const char *name = type_text(c, type);
    uint32_t t = new_temp(c);
    uint32_t k;
    buf_fmt(&c->body, "    %s ag_t%u = (%s)rt_box_alloc_owned(sizeof(struct %s));\n",
            name, (unsigned)t, name, name);
    if (tag != UINT32_MAX) {
        buf_fmt(&c->body, "    ag_t%u->tag = %u;\n", (unsigned)t,
                (unsigned)tag);
    }
    for (k = 0; k < count; k++) {
        buf_fmt(&c->body, "    ag_t%u->%sf%u = %s;\n", (unsigned)t, member,
                (unsigned)k, operand(c, base + k));
    }
    c->depth = base;
    push_value(c, temp_value(c, t, type));
    return true;
}

static bool emit_slot_op(CFn *c, const BcInstr *ins) {
    Buf *b = &c->body;
    uint32_t d = c->depth;
    TypeId st = (TypeId)ins->operand;
    TypeLayout tl;
    const char *wrap = slot_wrapper_name(c->mod, st);
    unsigned size;
    if (!layout_type(c->mod, st, &tl)) {
        return cfn_fail(c, "invalid slot type layout");
    }
    size = (unsigned)tl.size;
    switch ((BcOp)ins->op) {
    case BC_SLOT_LOAD: {
        const char *buf = operand(c, d - 2u);
        const char *index = operand(c, d - 1u);
        uint32_t out = push_declared(c, d - 2u, st);
        /* Mirror rt_buf_get_fast's NULL (R0000) and bounds (R0010) traps,
         * then access the slot through its typed wrapper or aggregate type. */
        buf_fmt(b, "    { RtBuf *ag_b = %s;\n", buf);
        buf_str(b, "      if (ag_b == NULL) rt_trap(RT_TRAP_R0000);\n");
        buf_fmt(b, "      int64_t ag_i = %s;\n", index);
        buf_str(b, "      if ((uint64_t)ag_i >= ag_b->cap) rt_trap(RT_TRAP_R0010);\n");
        buf_str(b, "      const uint8_t *restrict ag_slots = ag_b->slots;\n");
        buf_fmt(b, "      ag_t%u = ", (unsigned)out);
        emit_slot_place(b, c->mod, st, wrap, "ag_slots", size, true);
        buf_str(b, "; }\n");
        break;
    }
    case BC_SLOT_STORE: {
        const char *buf;
        const char *index;
        const char *value = operand(c, d - 1u);
        before_memory_write(c, d - 3u);
        buf = operand(c, d - 3u);
        index = operand(c, d - 2u);
        c->depth = d - 3u;
        /* Mirror rt_buf_set_fast's NULL (R0000) and bounds (R0010) traps,
         * then access the slot through its typed wrapper or aggregate type. */
        buf_fmt(b, "    { %s ag_v = %s;\n", type_text(c, st), value);
        buf_fmt(b, "      RtBuf *ag_b = %s;\n", buf);
        buf_str(b, "      if (ag_b == NULL) rt_trap(RT_TRAP_R0000);\n");
        buf_fmt(b, "      int64_t ag_i = %s;\n", index);
        buf_str(b, "      if ((uint64_t)ag_i >= ag_b->cap) rt_trap(RT_TRAP_R0010);\n");
        /* A capacity is an int64_t, which lets the C compiler drop the
         * overflow check of the `len + 1` that follows a push. */
        buf_str(b, "      if (ag_i < 0 || ag_i == INT64_MAX) __builtin_unreachable();\n");
        buf_str(b, "      uint8_t *restrict ag_slots = ag_b->slots;\n");
        buf_str(b, "      ");
        emit_slot_place(b, c->mod, st, wrap, "ag_slots", size, false);
        buf_str(b, " = ag_v; }\n");
        break;
    }
    case BC_SLOT_RESERVE: {
        const char *buf;
        const char *cap;
        before_memory_write(c, d - 2u);
        buf = operand(c, d - 2u);
        cap = operand(c, d - 1u);
        c->depth = d - 2u;
        buf_fmt(b, "    rt_buf_reserve_sized(%s, %s, %uu);\n", buf, cap, size);
        break;
    }
    case BC_SLOT_REF: {
        const char *buf = operand(c, d - 2u);
        const char *index = operand(c, d - 1u);
        TypeId ref_ty = (ins->imm & 1u) != 0 ? c->mut_ref[st] : c->shared_ref[st];
        uint32_t out = push_declared(c, d - 2u, ref_ty);
        buf_fmt(b, "    { RtBuf *ag_b = %s;\n", buf);
        buf_str(b, "      if (ag_b == NULL) rt_trap(RT_TRAP_R0000);\n");
        buf_fmt(b, "      int64_t ag_i = %s;\n", index);
        buf_str(b, "      if ((uint64_t)ag_i >= ag_b->cap) rt_trap(RT_TRAP_R0010);\n");
        buf_fmt(b, "      ag_t%u = (void *)(ag_b->slots + (size_t)ag_i * %uu); }\n",
                (unsigned)out, size);
        break;
    }
    case BC_FIELD_REF: {
        uint32_t field = (uint32_t)(ins->imm >> 32);
        TypeId ft = c->mod->types[st].field_types[field];
        TypeId ref_ty = (ins->imm & 1u) != 0 ? c->mut_ref[ft] : c->shared_ref[ft];
        const char *base = operand(c, d - 1u);
        uint32_t out = push_declared(c, d - 1u, ref_ty);
        /* A recursive struct is a pointer to its fields. */
        buf_fmt(b, "    ag_t%u = (void *)&(%s(", (unsigned)out,
                layout_type_is_recursive(c->mod, st) ? "*" : "");
        emit_value_type(b, c->mod, st);
        buf_fmt(b, " *)%s)->f%u;\n", base, (unsigned)field);
        break;
    }
    case BC_SLOT_TRY_PUSH: {
        const char *buf;
        const char *index;
        const char *limit;
        const char *value;
        uint32_t base = d - 4u;
        uint32_t out;
        before_memory_write(c, base);
        buf = operand(c, base);
        index = operand(c, base + 1u);
        limit = operand(c, base + 2u);
        value = operand(c, base + 3u);
        out = push_declared(c, base, (TypeId)TID_I64);
        buf_fmt(b, "    { %s ag_v = %s;\n", type_text(c, st), value);
        buf_fmt(b, "      RtBuf *ag_b = %s;\n", buf);
        buf_str(b, "      uint8_t *restrict ag_slots = (ag_b != NULL) ? ag_b->slots : NULL;\n");
        buf_fmt(b, "      int64_t ag_i = %s;\n", index);
        buf_fmt(b, "      int64_t ag_c = %s;\n", limit);
        buf_str(b, "      int64_t ag_r = -1;\n"
                   "      if ((uint64_t)ag_i < (ag_c > 0 ? (uint64_t)ag_c : 0u) &&\n"
                   "          ag_b != NULL && (uint64_t)ag_i < ag_b->cap) {\n");
        buf_str(b, "        ");
        emit_slot_place(b, c->mod, st, wrap, "ag_slots", size, false);
        buf_str(b, " = ag_v;\n");
        buf_str(b, "        ag_r = ag_i + 1;\n"
                   "      }\n");
        buf_fmt(b, "      ag_t%u = ag_r; }\n", (unsigned)out);
        break;
    }
    default: { /* BC_SLOT_GET_OPT */
        TypeId opt = (TypeId)ins->imm;
        uint32_t base = d - 3u;
        const char *buf = operand(c, base);
        const char *index = operand(c, base + 1u);
        const char *limit = operand(c, base + 2u);
        uint32_t out = push_declared(c, base, opt);
        buf_fmt(b, "    { ag_ty_%u ag_o = {0};\n", (unsigned)opt);
        buf_fmt(b, "      RtBuf *ag_b_raw = %s;\n", buf);
        /* Select the empty-buffer sentinel without a branch so the field loads
         * below stay unconditional and can be hoisted out of read loops. */
        buf_str(b, "      uintptr_t ag_b_mask = (uintptr_t)0 - (uintptr_t)(ag_b_raw != NULL);\n"
                   "      const RtBuf *ag_b = (const RtBuf *)(((uintptr_t)ag_b_raw & ag_b_mask) | ((uintptr_t)&ag_buf_zero & ~ag_b_mask));\n");
        buf_str(b, "      uint8_t *restrict ag_slots = ag_b->slots;\n");
        buf_fmt(b, "      int64_t ag_i = %s;\n", index);
        buf_fmt(b, "      int64_t ag_l = %s;\n", limit);
        buf_str(b, "      uint64_t ag_cap = (uint64_t)ag_b->cap;\n"
                   "      uint64_t ag_lim = ag_l > 0 ? (uint64_t)ag_l : 0u;\n"
                   "      if (ag_lim > ag_cap) ag_lim = ag_cap;\n"
                   "      if ((uint64_t)ag_i < ag_lim) {\n");
        buf_str(b, "        ag_o.tag = 1u;\n");
        buf_str(b, "        ag_o.u.v1.f0 = ");
        emit_slot_place(b, c->mod, st, wrap, "ag_slots", size, true);
        buf_str(b, ";\n");
        buf_str(b, "      }\n");
        buf_fmt(b, "      ag_t%u = ag_o; }\n", (unsigned)out);
        break;
    }
    }
    return true;
}

static bool emit_slice_op(CFn *c, const BcInstr *ins) {
    const BcModule *mod = c->mod;
    Buf *b = &c->body;
    uint32_t d = c->depth;
    uint32_t base;
    TypeId st;
    TypeId elem;
    TypeLayout tl;
    switch ((BcOp)ins->op) {
    case BC_MAKE_SLICE: {
        uint32_t local = (uint32_t)ins->imm;
        TypeId at;
        if (!is_slice_kind(mod, (TypeId)ins->operand) ||
            ins->imm >= c->fn->local_count) {
            return cfn_fail(c, "invalid slice creation in C emitter");
        }
        at = c->fn->local_types[local];
        if (bc_kind_of(mod, at) != TY_ARRAY) {
            return cfn_fail(c, "invalid slice source array in C emitter");
        }
        c->locals[local] |= CL_USED | CL_READ;
        push_expr(c, d, (TypeId)ins->operand, 0,
                  "((ag_slice){ (void *)&ag_l%u.d[0], UINT64_C(%u) })",
                  (unsigned)local, (unsigned)mod->types[at].array_len);
        return true;
    }
    case BC_SLICE_NEW: {
        uint32_t count = (uint32_t)ins->imm;
        const char *name;
        uint32_t t;
        uint32_t k;
        st = (TypeId)ins->operand;
        base = d - count;
        if (!is_slice_kind(mod, st)) {
            return cfn_fail(c, "invalid slice literal type in C emitter");
        }
        elem = mod->types[st].base;
        if (!layout_type(mod, elem, &tl)) {
            return cfn_fail(c, "invalid slice element layout in C emitter");
        }
        name = type_text(c, elem);
        t = new_temp(c);
        buf_fmt(b, "    ag_slice ag_t%u = { rt_slice_alloc(UINT64_C(%u), %uu), UINT64_C(%u) };\n",
                (unsigned)t, (unsigned)count, (unsigned)tl.size,
                (unsigned)count);
        for (k = 0; k < count; k++) {
            buf_fmt(b, "    ((%s *)ag_t%u.ptr)[%u] = %s;\n", name,
                    (unsigned)t, (unsigned)k, operand(c, base + k));
        }
        c->depth = base;
        push_value(c, temp_value(c, t, st));
        return true;
    }
    case BC_SLICE_LEN:
        push_expr(c, d - 1u, (TypeId)TID_I64, 0, "((int64_t)%s.len)",
                  operand(c, d - 1u));
        return true;
    default:
        break;
    }
    base = ins->op == (uint8_t)BC_SLICE_GET ? d - 2u : d - 3u;
    st = c->stack[base].type;
    if (!is_slice_kind(mod, st)) {
        return cfn_fail(c, "invalid slice type in C emitter");
    }
    elem = mod->types[st].base;
    {
        const char *s = atom(c, base);
        const char *i = atom(c, base + 1u);
        if (ins->op == (uint8_t)BC_SLICE_RANGE) {
            const char *hi = atom(c, base + 2u);
            if (!layout_type(mod, elem, &tl)) {
                return cfn_fail(c, "invalid slice range element layout");
            }
            buf_fmt(b, "    if (%s < 0 || %s < %s || (uint64_t)%s > %s.len) rt_trap(RT_TRAP_R0010);\n",
                    i, hi, i, hi, s);
            push_expr(c, base, st, 0,
                      "((ag_slice){ %s.ptr == NULL ? NULL : (void *)((uintptr_t)%s.ptr + (uintptr_t)%s * %uu), (uint64_t)(%s - %s) })",
                      s, s, i, (unsigned)tl.size, hi, i);
            return true;
        }
        buf_fmt(b, "    if ((uint64_t)%s >= %s.len || %s.ptr == NULL) rt_trap(RT_TRAP_R0010);\n",
                i, s, s);
        if (ins->op == (uint8_t)BC_SLICE_GET) {
            push_expr(c, base, elem, CV_MEM, "(((%s *)%s.ptr)[(size_t)%s])",
                      type_text(c, elem), s, i);
            return true;
        }
        if (bc_kind_of(mod, st) != TY_SLICE_MUT) {
            return cfn_fail(c, "slice write is not mutable");
        }
        before_memory_write(c, base);
        buf_fmt(b, "    ((%s *)%s.ptr)[(size_t)%s] = %s;\n",
                type_text(c, elem), s, i, operand(c, base + 2u));
        c->depth = base;
    }
    return true;
}

/* Integer and float arithmetic, comparisons, bit operations and shifts. */
static bool emit_binary(CFn *c, const BcInstr *ins) {
    BcOp op = (BcOp)ins->op;
    uint32_t base = c->depth - 2u;
    const char *l = operand(c, base);
    const char *r = operand(c, base + 1u);
    TypeId bt = TID_INVALID;
    bool is_cmp = false;
    bool is_float;
    const char *suffix;
    const char *cop = NULL;
    const char *helper = NULL;
    if (!binary_type(op, &bt, &is_cmp)) {
        return cfn_fail(c, "unsupported opcode in C emitter");
    }
    is_float = bt == TID_F32 || bt == TID_F64;
    suffix = type_suffix(c, bt);
    switch (op) {
    case BC_EQ_I32: case BC_EQ_I64: case BC_EQ_U32: case BC_EQ_U64:
    case BC_EQ_F32: case BC_EQ_F64: cop = "=="; break;
    case BC_NE_I32: case BC_NE_I64: case BC_NE_U32: case BC_NE_U64:
    case BC_NE_F32: case BC_NE_F64: cop = "!="; break;
    case BC_LT_I32: case BC_LT_I64: case BC_LT_U32: case BC_LT_U64:
    case BC_LT_F32: case BC_LT_F64: cop = "<"; break;
    case BC_LE_I32: case BC_LE_I64: case BC_LE_U32: case BC_LE_U64:
    case BC_LE_F32: case BC_LE_F64: cop = "<="; break;
    case BC_GT_I32: case BC_GT_I64: case BC_GT_U32: case BC_GT_U64:
    case BC_GT_F32: case BC_GT_F64: cop = ">"; break;
    case BC_GE_I32: case BC_GE_I64: case BC_GE_U32: case BC_GE_U64:
    case BC_GE_F32: case BC_GE_F64: cop = ">="; break;
    case BC_ADD_I32: case BC_ADD_I64: case BC_ADD_U32: case BC_ADD_U64:
    case BC_ADD_F32: case BC_ADD_F64: helper = "add"; cop = "+"; break;
    case BC_SUB_I32: case BC_SUB_I64: case BC_SUB_U32: case BC_SUB_U64:
    case BC_SUB_F32: case BC_SUB_F64: helper = "sub"; cop = "-"; break;
    case BC_MUL_I32: case BC_MUL_I64: case BC_MUL_U32: case BC_MUL_U64:
    case BC_MUL_F32: case BC_MUL_F64: helper = "mul"; cop = "*"; break;
    case BC_DIV_I32: case BC_DIV_I64: case BC_DIV_U32: case BC_DIV_U64:
    case BC_DIV_F32: case BC_DIV_F64: helper = "div"; cop = "/"; break;
    case BC_MOD_I32: case BC_MOD_I64: case BC_MOD_U32: case BC_MOD_U64:
        helper = "mod"; cop = "%"; break;
    case BC_AND_I32: case BC_AND_I64: case BC_AND_U32: case BC_AND_U64:
        cop = "&"; break;
    case BC_OR_I32: case BC_OR_I64: case BC_OR_U32: case BC_OR_U64:
        cop = "|"; break;
    case BC_XOR_I32: case BC_XOR_I64: case BC_XOR_U32: case BC_XOR_U64:
        cop = "^"; break;
    case BC_SHL_I32: case BC_SHL_I64: case BC_SHL_U32: case BC_SHL_U64:
        helper = "shl"; break;
    case BC_SHR_I32: case BC_SHR_I64: case BC_SHR_U32: case BC_SHR_U64:
        helper = "shr"; break;
    default:
        return cfn_fail(c, "unsupported opcode in C emitter");
    }
    if (is_cmp) {
        push_expr(c, base, (TypeId)TID_BOOL, 0, "(%s %s %s)", l, cop, r);
        return true;
    }
    if (is_float) {
        push_expr(c, base, bt, 0, "rt_%s_%s(%s, %s)", helper, suffix, l, r);
        return true;
    }
    if (cop != NULL) {
        bool divides = cop[0] == '/' || cop[0] == '%';
        bool is_signed = bt == TID_I32 || bt == TID_I64;
        bool unchecked = helper == NULL ||
                         (ins->operand & BC_OPF_NOCHECK) != 0 ||
                         (!is_signed && !divides);
        if (unchecked && (!is_signed || divides)) {
            push_expr(c, base, bt, 0, "(%s %s %s)", l, cop, r);
            return true;
        }
        if (unchecked) {
            const char *u = bt == TID_I32 ? "uint32_t" : "uint64_t";
            push_expr(c, base, bt, 0, "((%s)((%s)%s %s (%s)%s))",
                      type_text(c, bt), u, l, cop, u, r);
            return true;
        }
    }
    push_now(c, base, bt, "rt_%s_%s(%s, %s)", helper, suffix, l, r);
    return true;
}

static bool emit_unary(CFn *c, const BcInstr *ins) {
    uint32_t at = c->depth - 1u;
    const char *x = operand(c, at);
    bool unchecked = (ins->operand & BC_OPF_NOCHECK) != 0;
    switch ((BcOp)ins->op) {
    case BC_NEG_I32:
        if (unchecked) {
            push_expr(c, at, (TypeId)TID_I32, 0,
                      "((int32_t)(0u - (uint32_t)%s))", x);
        } else {
            push_now(c, at, (TypeId)TID_I32, "rt_neg_i32(%s)", x);
        }
        break;
    case BC_NEG_I64:
        if (unchecked) {
            push_expr(c, at, (TypeId)TID_I64, 0,
                      "((int64_t)(0u - (uint64_t)%s))", x);
        } else {
            push_now(c, at, (TypeId)TID_I64, "rt_neg_i64(%s)", x);
        }
        break;
    case BC_NEG_F32:
        push_expr(c, at, (TypeId)TID_F32, 0, "rt_neg_f32(%s)", x);
        break;
    case BC_NEG_F64:
        push_expr(c, at, (TypeId)TID_F64, 0, "rt_neg_f64(%s)", x);
        break;
    case BC_NOT_BOOL:
        push_expr(c, at, (TypeId)TID_BOOL, 0, "(!%s)", x);
        break;
    case BC_BITNOT_I32:
        push_expr(c, at, (TypeId)TID_I32, 0, "((int32_t)((uint32_t)%s ^ UINT32_MAX))", x);
        break;
    case BC_BITNOT_I64:
        push_expr(c, at, (TypeId)TID_I64, 0, "((int64_t)((uint64_t)%s ^ UINT64_MAX))", x);
        break;
    case BC_BITNOT_U32:
        push_expr(c, at, (TypeId)TID_U32, 0, "((uint32_t)%s ^ UINT32_MAX)", x);
        break;
    default:
        push_expr(c, at, (TypeId)TID_U64, 0, "((uint64_t)%s ^ UINT64_MAX)", x);
        break;
    }
    return true;
}

static bool emit_aggregate_op(CFn *c, const BcInstr *ins) {
    const BcModule *mod = c->mod;
    Buf *b = &c->body;
    uint32_t d = c->depth;
    TypeId type = (TypeId)ins->operand;
    const BcTypeDef *td = &mod->types[type];
    bool boxed = type_is_boxed(c, type);
    const char *sel = boxed ? "->" : ".";
    switch ((BcOp)ins->op) {
    case BC_STRUCT_NEW: {
        uint32_t base = d - td->nfields;
        if (boxed) {
            return emit_new_boxed(c, type, base, "", td->nfields, UINT32_MAX);
        }
        push_expr(c, base, type, 0, "((ag_ty_%u){ %s })", (unsigned)type,
                  td->nfields == 0 ? "0"
                                   : operand_list(c, base, td->nfields));
        return true;
    }
    case BC_ENUM_NEW: {
        uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
        uint32_t nargs = (uint32_t)(ins->imm >> 32);
        uint32_t base = d - nargs;
        if (boxed) {
            return emit_new_boxed(c, type, base,
                                  text_fmt(c, "u.v%u.", (unsigned)variant),
                                  nargs, variant);
        }
        if (nargs == 0) {
            push_expr(c, base, type, 0, "((ag_ty_%u){ .tag = %u })",
                      (unsigned)type, (unsigned)variant);
        } else {
            push_expr(c, base, type, 0,
                      "((ag_ty_%u){ .tag = %u, .u.v%u = { %s } })",
                      (unsigned)type, (unsigned)variant, (unsigned)variant,
                      operand_list(c, base, nargs));
        }
        return true;
    }
    case BC_ARRAY_NEW: {
        uint32_t base = d - td->array_len;
        push_expr(c, base, type, 0, "((ag_ty_%u){ .d = { %s } })",
                  (unsigned)type,
                  td->array_len == 0 ? "0"
                                     : operand_list(c, base, td->array_len));
        return true;
    }
    case BC_FIELD_GET:
        push_expr(c, d - 1u, td->field_types[ins->imm],
                  (c->stack[d - 1u].flags & CV_ATOM) | (boxed ? CV_MEM : 0u),
                  "%s%sf%u", operand(c, d - 1u), sel, (unsigned)ins->imm);
        return true;
    case BC_ENUM_TAG:
        push_expr(c, d - 1u, (TypeId)TID_U32,
                  (c->stack[d - 1u].flags & CV_ATOM) | (boxed ? CV_MEM : 0u),
                  "%s%stag", operand(c, d - 1u), sel);
        return true;
    case BC_ENUM_PAYLOAD: {
        uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
        uint32_t field = (uint32_t)(ins->imm >> 32);
        push_expr(c, d - 1u, td->variants[variant].field_types[field],
                  (c->stack[d - 1u].flags & CV_ATOM) | (boxed ? CV_MEM : 0u),
                  "%s%su.v%u.f%u", operand(c, d - 1u), sel,
                  (unsigned)variant, (unsigned)field);
        return true;
    }
    case BC_FIELD_SET: {
        /* The updated copy is discarded, so only a boxed write is visible. */
        const char *x = operand(c, d - 2u);
        const char *v = operand(c, d - 1u);
        if (boxed) {
            before_memory_write(c, d - 2u);
            buf_fmt(b, "    %s->f%u = %s;\n", x, (unsigned)ins->imm, v);
        } else {
            buf_fmt(b, "    (void)%s;\n    (void)%s;\n", x, v);
        }
        c->depth = d - 2u;
        return true;
    }
    case BC_FIELD_SET_LOCAL: {
        uint32_t field = (uint32_t)(ins->imm >> 32);
        uint32_t local = (uint32_t)(ins->imm & UINT32_MAX);
        before_local_write(c, d - 1u, local);
        if (boxed) {
            c->locals[local] |= CL_READ;
            before_memory_write(c, d - 1u);
        }
        buf_fmt(b, "    ag_l%u%sf%u = %s;\n", (unsigned)local, sel,
                (unsigned)field, operand(c, d - 1u));
        c->depth = d - 1u;
        return true;
    }
    case BC_FIELD_SET_REF:
        before_memory_write(c, d - 2u);
        if (boxed) {
            buf_fmt(b, "    (*(ag_ty_%u *)%s)->f%u = %s;\n", (unsigned)type,
                    operand(c, d - 2u), (unsigned)ins->imm,
                    operand(c, d - 1u));
        } else {
            buf_fmt(b, "    ((ag_ty_%u *)%s)->f%u = %s;\n", (unsigned)type,
                    operand(c, d - 2u), (unsigned)ins->imm,
                    operand(c, d - 1u));
        }
        c->depth = d - 2u;
        return true;
    case BC_ARRAY_GET:
    case BC_ARRAY_GET_NC: {
        const char *i;
        if (ins->op == (uint8_t)BC_ARRAY_GET) {
            i = atom(c, d - 1u);
            buf_fmt(b, "    if ((uint64_t)%s >= %uu) rt_trap(RT_TRAP_R0010);\n",
                    i, (unsigned)td->array_len);
        } else {
            i = operand(c, d - 1u);
        }
        push_expr(c, d - 2u, td->base,
                  c->stack[d - 2u].flags & c->stack[d - 1u].flags & CV_ATOM,
                  "%s.d[%s]", operand(c, d - 2u), i);
        return true;
    }
    default: { /* BC_ARRAY_SET_LOCAL, BC_ARRAY_SET_LOCAL_NC */
        uint32_t local = (uint32_t)ins->imm;
        const char *i;
        before_local_write(c, d - 2u, local);
        if (ins->op == (uint8_t)BC_ARRAY_SET_LOCAL) {
            i = atom(c, d - 2u);
            buf_fmt(b, "    if ((uint64_t)%s >= %uu) rt_trap(RT_TRAP_R0010);\n",
                    i, (unsigned)td->array_len);
        } else {
            i = operand(c, d - 2u);
        }
        buf_fmt(b, "    ag_l%u.d[%s] = %s;\n", (unsigned)local, i,
                operand(c, d - 1u));
        c->depth = d - 2u;
        return true;
    }
    }
}

static bool emit_deref(CFn *c, const BcInstr *ins) {
    Buf *b = &c->body;
    bool load = ins->op == (uint8_t)BC_DEREF_LOAD;
    uint32_t base = load ? c->depth - 1u : c->depth - 2u;
    TypeId ref_ty = c->stack[base].type;
    bool raw = is_ptr_kind(c->mod, ref_ty);
    TypeId target;
    const char *name;
    if (!raw && !is_ref_kind(c->mod, ref_ty)) {
        return cfn_fail(c, load ? "invalid deref load type"
                                : "invalid deref store type");
    }
    target = c->mod->types[ref_ty].base;
    name = type_text(c, target);
    if (load && !raw) {
        push_expr(c, base, target, CV_MEM, "(*(%s *)%s)", name,
                  operand(c, base));
        return true;
    }
    if (!load) {
        before_memory_write(c, base);
    }
    if (raw) {
        const char *p = atom(c, base);
        buf_fmt(b, "    rt_ptr_check(%s);\n", p);
    }
    if (load) {
        push_now(c, base, target, "*(%s *)%s", name, operand(c, base));
        return true;
    }
    buf_fmt(b, "    *(%s *)%s = %s;\n", name, operand(c, base),
            operand(c, base + 1u));
    c->depth = base;
    return true;
}

static void emit_global_load(CFn *c, uint32_t index) {
    const BcGlobal *g = &c->mod->globals[index];
    TypeKind gk = bc_kind_of(c->mod, g->type);
    uint32_t d = c->depth;
    if ((g->flags & BC_GLOBAL_TLS) != 0) {
        push_expr(c, d, g->type, CV_MEM, "ag_g_%u", (unsigned)index);
    } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
        before_memory_write(c, d);
        if (gk == TY_F32 || gk == TY_F64) {
            push_now(c, d, g->type, "rt_atomic_load_%s(&ag_g_%u)",
                     gk == TY_F32 ? "f32" : "f64", (unsigned)index);
        } else {
            push_now(c, d, g->type,
                     "__atomic_load_n(&ag_g_%u, __ATOMIC_SEQ_CST)",
                     (unsigned)index);
        }
    } else {
        uint32_t t;
        before_memory_write(c, d);
        t = push_declared(c, d, g->type);
        buf_fmt(&c->body, "    rt_global_lock(); ag_t%u = ag_g_%u; rt_global_unlock();\n",
                (unsigned)t, (unsigned)index);
    }
}

static void emit_global_store(CFn *c, uint32_t index) {
    const BcGlobal *g = &c->mod->globals[index];
    TypeKind gk = bc_kind_of(c->mod, g->type);
    uint32_t at = c->depth - 1u;
    const char *v = operand(c, at);
    before_memory_write(c, at);
    if ((g->flags & BC_GLOBAL_TLS) != 0) {
        buf_fmt(&c->body, "    ag_g_%u = %s;\n", (unsigned)index, v);
    } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
        if (gk == TY_F32 || gk == TY_F64) {
            buf_fmt(&c->body, "    rt_atomic_store_%s(&ag_g_%u, %s);\n",
                    gk == TY_F32 ? "f32" : "f64", (unsigned)index, v);
        } else {
            buf_fmt(&c->body,
                    "    __atomic_store_n(&ag_g_%u, %s, __ATOMIC_SEQ_CST);\n",
                    (unsigned)index, v);
        }
    } else {
        buf_fmt(&c->body,
                "    rt_global_lock(); ag_g_%u = %s; rt_global_unlock();\n",
                (unsigned)index, v);
    }
    c->depth = at;
}

static bool emit_str_from(CFn *c, const BcInstr *ins) {
    TypeId src = (TypeId)ins->operand;
    uint32_t at = c->depth - 1u;
    const char *arg;
    uint32_t t;
    switch (bc_kind_of(c->mod, src)) {
    case TY_STR: arg = string_args(c, at); break;
    case TY_BOOL: case TY_I32: case TY_I64: case TY_U32: case TY_U64:
    case TY_F32: case TY_F64: arg = operand(c, at); break;
    default: return cfn_fail(c, "invalid str_from source type");
    }
    t = push_declared(c, at, (TypeId)TID_STR);
    if (ins->imm == 0 && src != (TypeId)TID_STR) {
        buf_fmt(&c->body, "    rt_str_from_%s(%s, &ag_t%u.ptr, &ag_t%u.len);\n",
                src == (TypeId)TID_BOOL ? "bool" : type_suffix(c, src), arg,
                (unsigned)t, (unsigned)t);
    } else {
        buf_fmt(&c->body,
                "    rt_str_fmt_%s(%s, UINT64_C(0x%016" PRIX64
                "), &ag_t%u.ptr, &ag_t%u.len);\n",
                src == (TypeId)TID_BOOL ? "bool" : type_suffix(c, src), arg,
                ins->imm, (unsigned)t, (unsigned)t);
    }
    return true;
}

static bool emit_closure_op(CFn *c, const BcInstr *ins) {
    const BcModule *mod = c->mod;
    Buf *b = &c->body;
    uint32_t cj;
    if (ins->op == (uint8_t)BC_MAKE_CLOSURE) {
        uint32_t target = ins->operand;
        TypeId ft = BC_CLOSURE_IMM_TYPE(ins->imm);
        uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
        uint32_t base = c->depth - ncap;
        uint32_t t;
        if ((size_t)target >= (size_t)mod->nfuncs ||
            (size_t)ft >= (size_t)mod->ntypes) {
            return cfn_fail(c, "invalid closure creation in C emitter");
        }
        if (ncap == 0) {
            push_expr(c, base, ft, 0, "((ag_fn){ &ag_invoke_%u, NULL })",
                      (unsigned)target);
            return true;
        }
        t = new_temp(c);
        buf_fmt(b, "    ag_env_%u *ag_t%u = (ag_env_%u *)rt_box_alloc(sizeof(ag_env_%u));\n",
                (unsigned)target, (unsigned)t, (unsigned)target,
                (unsigned)target);
        for (cj = 0; cj < ncap; cj++) {
            buf_fmt(b, "    ag_t%u->c%u = %s;\n", (unsigned)t, (unsigned)cj,
                    operand(c, base + cj));
        }
        c->depth = base;
        push_expr(c, base, ft, CV_NAMED, "((ag_fn){ &ag_invoke_%u, ag_t%u })",
                  (unsigned)target, (unsigned)t);
        return true;
    }
    {
        TypeId ft = (TypeId)ins->operand;
        const BcTypeDef *ftd = &mod->types[ft];
        const char *args = "NULL";
        const char *f;
        uint32_t np;
        uint32_t base;
        if (bc_kind_of(mod, ft) != TY_FN) {
            return cfn_fail(c, "invalid indirect call in C emitter");
        }
        np = ftd->nfields;
        base = c->depth - 1u - np;
        before_memory_write(c, base);
        f = atom(c, c->depth - 1u);
        if (np > 0) {
            uint32_t t;
            for (cj = 0; cj < np; cj++) {
                (void)temp_operand(c, base + cj);
            }
            t = new_temp(c);
            buf_fmt(b, "    const void *const ag_t%u[%u] = { ", (unsigned)t,
                    (unsigned)np);
            for (cj = 0; cj < np; cj++) {
                buf_fmt(b, "%s&%s", cj == 0 ? "" : ", ",
                        operand(c, base + cj));
            }
            buf_str(b, " };\n");
            args = text_fmt(c, "ag_t%u", (unsigned)t);
        }
        if (ftd->base == (TypeId)TID_VOID) {
            buf_fmt(b, "    %s.invoke(%s.env, %s, NULL);\n", f, f, args);
            c->depth = base;
        } else {
            uint32_t t = new_temp(c);
            buf_fmt(b, "    %s ag_t%u = {0};\n", type_text(c, ftd->base),
                    (unsigned)t);
            buf_fmt(b, "    %s.invoke(%s.env, %s, &ag_t%u);\n", f, f, args,
                    (unsigned)t);
            c->depth = base;
            push_value(c, temp_value(c, t, ftd->base));
        }
    }
    return true;
}

/* Jumps leave the remaining entries where the target expects them. */
static void emit_branch(CFn *c, const char *cond, uint32_t target) {
    buf_fmt(&c->body, "    if (%s) goto L%u;\n", cond, (unsigned)target);
}

static bool emit_instr(CFn *c, const BcInstr *ins) {
    const BcModule *mod = c->mod;
    Buf *b = &c->body;
    uint32_t d = c->depth;
    switch ((BcOp)ins->op) {
    case BC_NOP:
        break;
    case BC_PUSH_I32:
        push_const(c, (TypeId)TID_I32, int_text(c, (TypeId)TID_I32, ins->imm));
        break;
    case BC_PUSH_I64:
        push_const(c, (TypeId)TID_I64, int_text(c, (TypeId)TID_I64, ins->imm));
        break;
    case BC_PUSH_U32:
        push_const(c, (TypeId)TID_U32, int_text(c, (TypeId)TID_U32, ins->imm));
        break;
    case BC_PUSH_U64:
        push_const(c, (TypeId)TID_U64, int_text(c, (TypeId)TID_U64, ins->imm));
        break;
    case BC_PUSH_F32:
        push_const(c, (TypeId)TID_F32,
                   text_fmt(c, "rt_f32_from_bits(UINT32_C(0x%08" PRIX32 "))",
                            (uint32_t)ins->imm));
        break;
    case BC_PUSH_F64:
        push_const(c, (TypeId)TID_F64,
                   text_fmt(c, "rt_f64_from_bits(UINT64_C(0x%016" PRIX64 "))",
                            ins->imm));
        break;
    case BC_PUSH_BOOL:
        push_const(c, (TypeId)TID_BOOL, ins->imm != 0 ? "true" : "false");
        break;
    case BC_PUSH_STR:
        push_const(c, (TypeId)TID_STR,
                   text_fmt(c, "((ag_str){ ag_strtab_%u, UINT32_C(%u) })",
                            (unsigned)ins->operand,
                            (unsigned)mod->strings[ins->operand].len));
        c->stack[d].string = ins->operand;
        break;
    case BC_PTR_NULL: {
        push_const(c, (TypeId)ins->operand, "NULL");
        break;
    }
    case BC_PUSH_FN:
        push_const(c, (TypeId)ins->imm,
                   text_fmt(c, "((ag_generic_fn)&ag_cb_trampoline_%u)",
                            (unsigned)ins->operand));
        break;
    case BC_ZERO:
        push_const(c, (TypeId)ins->operand,
                   zero_text(c, (TypeId)ins->operand));
        break;
    case BC_BOX_FREE:
        buf_fmt(b, "    rt_box_free(%s);\n", operand(c, d - 1u));
        c->depth = d - 1u;
        break;
    case BC_BOX_NONNULL:
        push_expr(c, d - 1u, (TypeId)TID_BOOL, 0, "(%s != NULL)",
                  operand(c, d - 1u));
        break;
    case BC_STR_RETAIN:
        if (c->stack[d - 1u].string == CV_NO_STRING) {
            const char *s = atom(c, d - 1u);
            buf_fmt(b, "    rt_str_retain_fast(%s.ptr, %s.len);\n", s, s);
        }
        break;
    case BC_STR_RELEASE:
        if (c->stack[d - 1u].string == CV_NO_STRING) {
            const char *s = atom(c, d - 1u);
            buf_fmt(b, "    rt_str_release_fast(%s.ptr, %s.len);\n", s, s);
        }
        c->depth = d - 1u;
        break;
    case BC_LOAD:
        push_value(c, local_value(c, ins->operand));
        break;
    case BC_STORE: {
        const char *v = operand(c, d - 1u);
        const char *name = text_fmt(c, "ag_l%u", (unsigned)ins->operand);
        if (strcmp(v, name) == 0) {
            buf_fmt(b, "    (void)%s;\n", name);
            c->depth = d - 1u;
            break;
        }
        before_local_write(c, d - 1u, ins->operand);
        buf_fmt(b, "    %s = %s;\n", name, v);
        c->depth = d - 1u;
        break;
    }
    case BC_GLOBAL_LOAD:
        emit_global_load(c, ins->operand);
        break;
    case BC_GLOBAL_STORE:
        emit_global_store(c, ins->operand);
        break;
    case BC_MAKE_GLOBAL_REF: {
        TypeId g = mod->globals[ins->operand].type;
        TypeId ref_ty = ins->imm != 0 ? c->mut_ref[g] : c->shared_ref[g];
        if (ref_ty == TID_INVALID) {
            return cfn_fail(c, "missing global reference type");
        }
        push_expr(c, d, ref_ty, CV_ATOM, "((void *)&ag_g_%u)",
                  (unsigned)ins->operand);
        break;
    }
    case BC_MAKE_REF: {
        TypeId t = c->fn->local_types[ins->operand];
        c->locals[ins->operand] |= CL_USED | CL_READ;
        push_expr(c, d, ins->imm != 0 ? c->mut_ref[t] : c->shared_ref[t],
                  CV_ATOM, "((void *)&ag_l%u)", (unsigned)ins->operand);
        break;
    }
    case BC_POP:
        if ((c->stack[d - 1u].flags & CV_NAMED) != 0 ||
            c->stack[d - 1u].locals != 0) {
            buf_fmt(b, "    (void)%s;\n", operand(c, d - 1u));
        }
        c->depth = d - 1u;
        break;
    case BC_NEG_I32: case BC_NEG_I64: case BC_NEG_F32: case BC_NEG_F64:
    case BC_NOT_BOOL: case BC_BITNOT_I32: case BC_BITNOT_I64:
    case BC_BITNOT_U32: case BC_BITNOT_U64:
        return emit_unary(c, ins);
    case BC_EQ_BOOL:
    case BC_NE_BOOL:
        push_expr(c, d - 2u, (TypeId)TID_BOOL, 0, "(%s %s %s)",
                  operand(c, d - 2u),
                  ins->op == (uint8_t)BC_EQ_BOOL ? "==" : "!=",
                  operand(c, d - 1u));
        break;
    case BC_EQ_STR:
    case BC_NE_STR: {
        const char *l = string_args(c, d - 2u);
        const char *r = string_args(c, d - 1u);
        push_now(c, d - 2u, (TypeId)TID_BOOL, "%srt_str_eq(%s, %s)",
                 ins->op == (uint8_t)BC_NE_STR ? "!" : "", l, r);
        break;
    }
    case BC_LT_STR: case BC_LE_STR: case BC_GT_STR: case BC_GE_STR: {
        const char *l = string_args(c, d - 2u);
        const char *r = string_args(c, d - 1u);
        push_now(c, d - 2u, (TypeId)TID_BOOL, "rt_str_cmp(%s, %s) %s 0", l, r,
                 ins->op == (uint8_t)BC_LT_STR ? "<" :
                 ins->op == (uint8_t)BC_LE_STR ? "<=" :
                 ins->op == (uint8_t)BC_GT_STR ? ">" : ">=");
        break;
    }
    case BC_STR_GET: {
        const char *s = string_args(c, d - 2u);
        push_now(c, d - 2u, (TypeId)TID_I32, "rt_str_byte_fast(%s, %s)", s,
                 operand(c, d - 1u));
        break;
    }
    case BC_STR_FROM:
        return emit_str_from(c, ins);
    case BC_CALL:
        return emit_call(c, ins);
    case BC_CALL_INDIRECT: {
        const BcTypeDef *ftd = &mod->types[ins->operand];
        uint32_t nargs = (uint32_t)ins->imm;
        uint32_t base = d - nargs - 1u;
        const char *text = text_fmt(c, "ag_fninvoke_%u(%s)",
                                    (unsigned)ins->operand,
                                    operand_list(c, base, nargs + 1u));
        before_memory_write(c, base);
        if (ftd->base == (TypeId)TID_VOID) {
            buf_fmt(b, "    %s;\n", text);
            c->depth = base;
        } else {
            push_now_text(c, base, ftd->base, text);
        }
        break;
    }
    case BC_CALL_BUILTIN:
        return emit_builtin(c, ins);
    case BC_STRUCT_NEW: case BC_ENUM_NEW: case BC_ARRAY_NEW:
    case BC_FIELD_GET: case BC_ENUM_TAG: case BC_ENUM_PAYLOAD:
    case BC_FIELD_SET: case BC_FIELD_SET_LOCAL: case BC_FIELD_SET_REF:
    case BC_ARRAY_GET: case BC_ARRAY_GET_NC:
    case BC_ARRAY_SET_LOCAL: case BC_ARRAY_SET_LOCAL_NC:
        return emit_aggregate_op(c, ins);
    case BC_SLOT_LOAD: case BC_SLOT_STORE: case BC_SLOT_TRY_PUSH:
    case BC_SLOT_GET_OPT: case BC_SLOT_RESERVE: case BC_SLOT_REF:
    case BC_FIELD_REF:
        return emit_slot_op(c, ins);
    case BC_MAKE_SLICE: case BC_SLICE_NEW: case BC_SLICE_LEN:
    case BC_SLICE_GET: case BC_SLICE_SET: case BC_SLICE_RANGE:
        return emit_slice_op(c, ins);
    case BC_DEREF_LOAD: case BC_DEREF_STORE:
        return emit_deref(c, ins);
    case BC_PTR_ADD:
    case BC_PTR_SUB: {
        TypeId pt = (TypeId)ins->operand;
        TypeLayout tl;
        if (!is_ptr_kind(mod, pt)) {
            return cfn_fail(c, "invalid pointer arithmetic type in C emitter");
        }
        if (!layout_type(mod, mod->types[pt].base, &tl)) {
            return cfn_fail(c, "invalid pointer element layout");
        }
        if (ins->op == (uint8_t)BC_PTR_SUB) {
            const char *n = atom(c, d - 1u);
            buf_fmt(b, "    if (%s == INT64_MIN) rt_trap(RT_TRAP_R0002);\n",
                    n);
            push_now(c, d - 2u, pt, "rt_ptr_add(%s, -%s, %uu)",
                     operand(c, d - 2u), n, (unsigned)tl.size);
        } else {
            push_now(c, d - 2u, pt, "rt_ptr_add(%s, %s, %uu)",
                     operand(c, d - 2u), operand(c, d - 1u),
                     (unsigned)tl.size);
        }
        break;
    }
    case BC_CAST:
        return emit_cast(c, ins);
    case BC_SPAWN: {
        uint32_t nargs = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
        bool is_async = (ins->imm & BC_SPAWN_ASYNC_FLAG) != 0;
        uint32_t base = d - nargs;
        uint32_t t;
        uint32_t k;
        before_memory_write(c, base);
        t = new_temp(c);
        buf_fmt(b, "    ag_spawn_args_%u *ag_t%u = (ag_spawn_args_%u *)rt_alloc_checked(sizeof(*ag_t%u));\n",
                (unsigned)ins->operand, (unsigned)t, (unsigned)ins->operand,
                (unsigned)t);
        if (nargs == 0) {
            buf_fmt(b, "    ag_t%u->d = 0;\n", (unsigned)t);
        }
        for (k = 0; k < nargs; k++) {
            buf_fmt(b, "    ag_t%u->a%u = %s;\n", (unsigned)t, (unsigned)k,
                    operand(c, base + k));
        }
        push_now(c, base, (TypeId)TID_THREAD,
                 "%s(ag_spawn_trampoline_%u, ag_t%u)",
                 is_async ? "rt_task_spawn" : "rt_thread_spawn",
                 (unsigned)ins->operand, (unsigned)t);
        break;
    }
    case BC_SCOPE_ENTER:
        before_memory_write(c, d);
        buf_str(b, "    rt_scope_enter();\n");
        break;
    case BC_SCOPE_EXIT:
        before_memory_write(c, d);
        buf_str(b, "    rt_scope_exit();\n");
        break;
    case BC_SCOPE_TRACK: {
        const char *t = atom(c, d - 1u);
        buf_fmt(b, "    rt_scope_track(%s);\n", t);
        break;
    }
    case BC_SELECT_BEGIN:
        buf_str(b, "    rt_select_begin();\n");
        break;
    case BC_SELECT_ARM:
        if (ins->operand == 0u) {
            buf_fmt(b, "    rt_select_add_recv(%s);\n",
                    operand_list(c, d - 2u, 2u));
            c->depth = d - 2u;
        } else if (ins->operand == 1u) {
            const char *v = temp_operand(c, d - 1u);
            buf_fmt(b, "    rt_select_add_send(%s, &%s);\n",
                    operand(c, d - 2u), v);
            c->depth = d - 2u;
        } else if (ins->operand == 2u) {
            buf_fmt(b, "    rt_select_add_closed(%s);\n",
                    operand(c, d - 1u));
            c->depth = d - 1u;
        } else {
            buf_str(b, "    rt_select_add_default();\n");
        }
        break;
    case BC_SELECT_RUN:
        before_memory_write(c, d);
        push_now(c, d, (TypeId)TID_I64, "rt_select_run()");
        break;
    case BC_MAKE_CLOSURE: case BC_CALL_FN:
        return emit_closure_op(c, ins);
    case BC_CONTRACT_CHECK: {
        int trap_code;
        switch ((ContractKind)ins->operand) {
        case CONTRACT_REQUIRES: trap_code = RT_TRAP_R0006; break;
        case CONTRACT_ENSURES: trap_code = RT_TRAP_R0007; break;
        case CONTRACT_INVARIANT: trap_code = RT_TRAP_R0008; break;
        case CONTRACT_DECREASES: trap_code = RT_TRAP_R0009; break;
        default: return cfn_fail(c, "invalid contract check in C emitter");
        }
        buf_fmt(b, "    if (!%s) rt_trap((RtTrap)%d);\n", operand(c, d - 1u),
                trap_code);
        c->depth = d - 1u;
        break;
    }
    case BC_THROW: {
        const char *x;
        if (bc_kind_of(mod, (TypeId)ins->operand) != TY_ENUM) {
            return cfn_fail(c, "invalid throw in C emitter");
        }
        x = atom(c, d - 1u);
        buf_fmt(b, "    if (%s.tag == 0u) rt_exc_throw_str(%s.tag, %s.u.v0.f0.ptr, %s.u.v0.f0.len);\n",
                x, x, x, x);
        buf_fmt(b, "    else rt_exc_throw_i64(%s.tag, %s.u.v1.f0);\n", x, x);
        c->depth = d - 1u;
        break;
    }
    case BC_EXC_TAKE: {
        unsigned slot = (unsigned)ins->operand;
        before_local_write(c, d, ins->operand);
        buf_str(b, "    { RtException ag_ex = rt_exc_take();\n");
        buf_fmt(b, "      ag_l%u.tag = ag_ex.tag;\n", slot);
        buf_fmt(b, "      if (ag_ex.tag == 0u) ag_l%u.u.v0.f0 = (ag_str){ ag_ex.str, ag_ex.str_len };\n",
                slot);
        buf_fmt(b, "      else ag_l%u.u.v1.f0 = ag_ex.i64; }\n", slot);
        break;
    }
    case BC_JMP:
        if (ins->operand == c->pc + 1u && c->jumps_in[ins->operand] == 1u) {
            /* The only way to the next instruction: the block goes on. */
            c->jumps_in[ins->operand] = 0;
            break;
        }
        settle_stack(c);
        buf_fmt(b, "    goto L%u;\n", (unsigned)ins->operand);
        c->depth = 0;
        break;
    case BC_JMP_IF_FALSE:
    case BC_JMP_IF_TRUE: {
        CValue cond;
        if (d > 1u && (c->stack[d - 1u].flags & CV_SLOT) != 0) {
            save_value(c, d - 1u); /* settling may overwrite what it reads */
        }
        cond = c->stack[d - 1u];
        c->depth = d - 1u;
        settle_stack(c);
        emit_branch(c, text_fmt(c, "%s%s",
                                ins->op == (uint8_t)BC_JMP_IF_FALSE ? "!" : "",
                                cond.text),
                    ins->operand);
        break;
    }
    case BC_EXC_CHECK:
        /* Handlers start with an empty operand stack. */
        emit_branch(c, "rt_exc_pending()", ins->operand);
        break;
    case BC_RETURN_VALUE:
        if (c->track_frames) {
            buf_fmt(b, "    { rt_frame_leave(); return %s; }\n",
                    operand(c, d - 1u));
        } else {
            buf_fmt(b, "    return %s;\n", operand(c, d - 1u));
        }
        c->depth = 0;
        break;
    case BC_RETURN_VOID:
        if (c->track_frames) {
            buf_str(b, "    rt_frame_leave();\n");
        }
        buf_str(b, "    return;\n");
        c->depth = 0;
        break;
    case BC_TRAP_INTERNAL:
        buf_str(b, "    rt_trap(RT_TRAP_R0000);\n");
        c->depth = 0;
        break;
    default:
        return emit_binary(c, ins);
    }
    return true;
}

static bool instr_jump_target(const BcInstr *ins, uint32_t *target) {
    switch ((BcOp)ins->op) {
    case BC_JMP: case BC_JMP_IF_FALSE: case BC_JMP_IF_TRUE: case BC_EXC_CHECK:
        *target = ins->operand;
        return true;
    default:
        return false;
    }
}

static bool op_ends_block(BcOp op) {
    return op == BC_JMP || op == BC_RETURN_VALUE || op == BC_RETURN_VOID ||
           op == BC_TRAP_INTERNAL;
}

static bool emit_function_code(CFn *c) {
    const BcFunction *fn = c->fn;
    const FnAnalysis *an = c->an;
    Buf *b = &c->body;
    uint32_t pc_edges;
    uint32_t last_line = 0;
    bool falls_through = true;
    for (pc_edges = 0; pc_edges < fn->code_len; pc_edges++) {
        uint32_t target;
        if (an->reachable[pc_edges] &&
            instr_jump_target(&fn->code[pc_edges], &target)) {
            c->jumps_in[target]++;
        }
    }
    for (c->pc = 0; c->pc < fn->code_len; c->pc++) {
        uint32_t pc = c->pc;
        const BcInstr *ins = &fn->code[pc];
        if (!an->reachable[pc]) {
            continue;
        }
        if (c->jumps_in[pc] != 0) {
            uint32_t k;
            uint32_t depth = (uint32_t)an->depth[pc];
            if (falls_through) {
                settle_stack(c);
            }
            close_scope(c);
            c->depth = 0;
            for (k = 0; k < depth; k++) {
                push_value(c, slot_value(c, k, stack_type_before(
                                                   an, pc, depth,
                                                   (int32_t)k)));
            }
        }
        if (ins->line != 0u && ins->line != last_line) {
            buf_fmt(b, "#line %u ", (unsigned)ins->line);
            buf_c_path(b, c->source_path);
            buf_str(b, "\n");
            last_line = ins->line;
        }
        if (c->jumps_in[pc] != 0) {
            buf_fmt(b, "L%u: ;\n", (unsigned)pc);
        }
        if (c->track_frames && ins->line != 0u && instr_may_trap(ins)) {
            buf_fmt(b, "    rt_set_loc(%u, %u);\n", (unsigned)ins->line,
                    (unsigned)ins->col);
        }
        if (c->depth != (uint32_t)an->depth[pc]) {
            return cfn_fail(c, "operand stack mismatch in C emitter");
        }
        if (!emit_instr(c, ins)) {
            return false;
        }
        if (c->depth == 0) {
            close_scope(c);
        }
        falls_through = !op_ends_block((BcOp)ins->op) ||
                        (ins->op == (uint8_t)BC_JMP &&
                         ins->operand == pc + 1u && c->jumps_in[pc + 1u] == 0);
    }
    if (falls_through) {
        buf_str(b, "    rt_trap(RT_TRAP_R0000);\n");
    }
    return true;
}

static bool emit_function(CFn *c, Buf *b, uint32_t index, bool is_static) {
    const BcModule *mod = c->mod;
    const BcFunction *fn = &mod->funcs[index];
    FnAnalysis an;
    uint32_t j;
    bool ok;
    if (!analyze_function(mod, fn, &an, c->err)) {
        return false;
    }
    c->fn = fn;
    c->an = &an;
    c->body.len = 0;
    c->depth = 0;
    c->text_cur = NULL;
    c->text_used = 0;
    c->ntemps = 0;
    c->in_scope = false;
    c->nslots = 0;
    if (fn->code_len > c->jumps_cap) {
        c->jumps_in = (uint32_t *)cfn_grow(c->jumps_in, &c->jumps_cap,
                                           fn->code_len, sizeof(uint32_t));
    }
    memset(c->jumps_in, 0, (size_t)fn->code_len * sizeof(uint32_t));
    if (fn->local_count > c->locals_cap) {
        c->locals = (uint8_t *)cfn_grow(c->locals, &c->locals_cap,
                                        fn->local_count, sizeof(uint8_t));
    }
    if (fn->local_count > 0) {
        memset(c->locals, 0, fn->local_count);
    }
    for (j = 0; j < fn->code_len; j++) {
        const BcInstr *ins = &fn->code[j];
        if (ins->op == (uint8_t)BC_MAKE_REF) {
            c->locals[ins->operand] |= CL_ADDRESSED;
        } else if (ins->op == (uint8_t)BC_MAKE_SLICE &&
                   ins->imm < fn->local_count) {
            c->locals[ins->imm] |= CL_ADDRESSED;
        }
    }
    ok = emit_function_code(c);
    analysis_free(&an);
    c->an = NULL;
    if (!ok) {
        return false;
    }

    if (is_static) {
        buf_str(b, "static ");
    }
    emit_value_type(b, mod, fn->ret_type);
    buf_str(b, " ");
    emit_fn_name(b, fn, index);
    buf_str(b, "(");
    for (j = 0; j < fn->nparams; j++) {
        buf_str(b, j == 0 ? "" : ", ");
        emit_param_type(b, mod, fn->local_types[j]);
        buf_fmt(b, " ag_l%u", (unsigned)j);
    }
    buf_str(b, fn->nparams == 0 ? "void) {\n" : ") {\n");
    if (c->track_frames) {
        buf_str(b, "    rt_frame_enter(\"");
        buf_bytes(b, fn->name, fn->name_len);
        buf_str(b, "\", ");
        buf_c_path(b, c->source_path);
        buf_str(b, ");\n");
    }
    for (j = 0; j < fn->local_count; j++) {
        if (j >= fn->nparams) {
            if ((c->locals[j] & CL_USED) == 0) {
                continue;
            }
            buf_fmt(b, "    %s ag_l%u = %s;\n",
                    type_text(c, fn->local_types[j]), (unsigned)j,
                    type_is_agg(c, fn->local_types[j])
                        ? "{0}" : zero_text(c, fn->local_types[j]));
        }
        if ((c->locals[j] & CL_READ) == 0) {
            buf_fmt(b, "    (void)ag_l%u;\n", (unsigned)j);
        }
    }
    for (j = 0; j < c->nslots; j++) {
        buf_fmt(b, "    %s ag_s%u_%s = %s;\n", type_text(c, c->slots[j].type),
                (unsigned)c->slots[j].pos,
                type_suffix(c, c->slots[j].type),
                zero_text(c, c->slots[j].type));
    }
    if (c->body.failed) {
        b->failed = true;
    }
    buf_bytes(b, c->body.data, c->body.len);
    buf_str(b, "}\n\n");
    return true;
}

/* Fixed prologue of every generated unit. */
static void emit_prologue(Buf *b, const BcModule *mod) {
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
               "#endif\n");
    /* Source comparisons may have a constant result, and enum payloads are
     * only read after a tag test that C compilers cannot always see. */
    buf_str(b, "#if defined(__GNUC__)\n"
               "#pragma GCC diagnostic ignored \"-Wtype-limits\"\n"
               "#pragma GCC diagnostic ignored \"-Wtautological-compare\"\n"
               "#endif\n"
               "#if defined(__clang__)\n"
               "#pragma GCC diagnostic ignored \"-Wself-assign\"\n"
               "#pragma GCC diagnostic ignored \"-Wparentheses-equality\"\n"
               "#elif defined(__GNUC__)\n"
               "#pragma GCC diagnostic ignored \"-Wmaybe-uninitialized\"\n"
               "#pragma GCC diagnostic ignored \"-Wuninitialized\"\n"
               "#endif\n\n");

    buf_str(b, "typedef struct ag_str { const uint8_t *ptr; uint32_t len; } ag_str;\n");
    buf_fmt(b, "_Static_assert(sizeof(ag_str) == %uu, \"ag_str layout\");\n",
            (unsigned)AEGIR_LAYOUT_STR_SIZE);
    buf_str(b, "typedef struct ag_slice { void *ptr; uint64_t len; } ag_slice;\n");
    buf_fmt(b, "_Static_assert(sizeof(ag_slice) == %uu, \"ag_slice layout\");\n",
            (unsigned)(AEGIR_LAYOUT_PTR_SIZE * 2u));
    if (module_has_fn_ptr(mod)) {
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
}

static bool emit_types_and_strings(Buf *b, const BcModule *mod,
                                   const CNames *names, const char **err) {
    uint32_t i;
    if (names != NULL ? names->buf_zero : module_uses_slot_get_opt(mod)) {
        /* Empty-buffer sentinel for slot_get_opt's NULL handle path. */
        buf_str(b, "static const RtBuf ag_buf_zero = { NULL, 0u };\n");
    }
    buf_str(b, "\n");

    /* String table data. */
    for (i = 0; i < mod->nstrings; i++) {
        const BcString *s = &mod->strings[i];
        uint32_t j;
        if (!c_named(names, CN_STRING, i)) {
            continue;
        }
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
        if (td->kind != (uint32_t)TY_ARRAY || !c_named(names, CN_TYPE, i)) {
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
            if (c_named(names, CN_TYPE, ti) &&
                (td->kind == (uint32_t)TY_STRUCT ||
                 td->kind == (uint32_t)TY_ENUM) &&
                layout_type_is_recursive(mod, (TypeId)ti)) {
                buf_fmt(b, "typedef struct ag_ty_%u *ag_ty_%u;\n",
                        (unsigned)ti, (unsigned)ti);
            }
        }
        for (ti = AEGIR_BUILTIN_TYPE_COUNT; ti < mod->ntypes; ti++) {
            const BcTypeDef *td = &mod->types[ti];
            if (!c_named(names, CN_TYPE, ti) ||
                (td->kind != (uint32_t)TY_STRUCT &&
                 td->kind != (uint32_t)TY_ENUM)) {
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

    return emit_c_ffi_decls(b, mod, NULL, err);
}

static bool emit_globals(Buf *b, const BcModule *mod, const CNames *names,
                         bool define) {
    uint32_t i;
    /* Mutable module globals. Scalar bool/integer/float cells use
     * sequentially consistent atomic operations; other values copy through
     * the runtime global lock. */
    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeKind gk = (TypeKind)mod->types[g->type].kind;
        if (names != NULL && !define) {
            if (!c_named(names, CN_GLOBAL, i)) {
                continue;
            }
            buf_str(b, "extern ");
            if ((g->flags & BC_GLOBAL_TLS) != 0) {
                buf_str(b, "AEGIR_RT_THREAD_LOCAL ");
            }
            emit_value_type(b, mod, g->type);
            buf_fmt(b, " ag_g_%u;\n", (unsigned)i);
            continue;
        }
        if (names == NULL) {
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

    return true;
}

/* copied marks functions this part holds a private copy of. */
static bool emit_prototypes(Buf *b, const BcModule *mod,
                            const EmitCOptions *opts, const CNames *names,
                            const bool *copied, const char **err) {
    uint32_t i;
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
        if ((fn->flags & BC_FUNC_EXTERN) != 0 || !c_named(names, CN_FN, i)) {
            continue;
        }
        if (c_function_is_static(opts, copied, i)) {
            buf_str(b, "static ");
        } else if (!c_defined_here(mod, opts, i)) {
            buf_str(b, "extern ");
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

    return true;
}

static bool emit_spawn_support(Buf *b, const BcModule *mod,
                               const CNames *names, const char **err) {
    bool *spawn_used;
    uint32_t i;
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
        if (!spawn_used[i] || !c_named(names, CN_SPAWN, i)) {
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
        buf_fmt(b, "static void ag_spawn_trampoline_%u(void *vp) {\n",
                (unsigned)i);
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

    return true;
}

/* Process entry wrapper. In a single unit it also refers to everything, so
 * unused definitions are not reported by the C compiler. */
static void emit_entry(Buf *b, const BcModule *mod, bool trap_frames,
                       bool whole) {
    uint32_t i;
    buf_str(b, "int main(int argc, char **argv) {\n");
    buf_fmt(b, "    rt_set_trap_report_frames(%s);\n",
            trap_frames ? "true" : "false");
    buf_str(b, "    rt_set_program_args(argc, argv);\n");
    for (i = 0; whole && i < mod->nstrings; i++) {
        buf_fmt(b, "    (void)ag_strtab_%u;\n", (unsigned)i);
    }
    for (i = 0; whole && i < mod->nfuncs; i++) {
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
}

/* Everything a mentioned aggregate or array is made of must be declared. */
static void c_names_close_types(CNames *names, const BcModule *mod) {
    bool *used = names->used[CN_TYPE];
    uint32_t *stack = NULL;
    size_t depth = 0;
    uint32_t i;
    stack = (uint32_t *)xmalloc_or_fatal(
        (size_t)(mod->ntypes + 1u) * sizeof(uint32_t));
    for (i = 0; i < mod->ntypes; i++) {
        if (used[i]) {
            stack[depth++] = i;
        }
    }
    while (depth > 0) {
        const BcTypeDef *td = &mod->types[stack[--depth]];
        uint32_t v;
        uint32_t j;
        if (td->kind == (uint32_t)TY_ARRAY && td->base < mod->ntypes &&
            !used[td->base]) {
            used[td->base] = true;
            stack[depth++] = td->base;
        }
        if (td->kind == (uint32_t)TY_STRUCT) {
            for (j = 0; j < td->nfields; j++) {
                TypeId ft = td->field_types[j];
                if (ft < mod->ntypes && !used[ft]) {
                    used[ft] = true;
                    stack[depth++] = ft;
                }
            }
        }
        for (v = 0; td->kind == (uint32_t)TY_ENUM && v < td->nvariants; v++) {
            for (j = 0; j < td->variants[v].nfields; j++) {
                TypeId ft = td->variants[v].field_types[j];
                if (ft < mod->ntypes && !used[ft]) {
                    used[ft] = true;
                    stack[depth++] = ft;
                }
            }
        }
    }
    free(stack);
}

/* Longest function worth a private copy in the parts that call it. */
#define C_COPY_MAX_CODE 40u

/* Give this part private copies of small functions defined in other parts, so
 * that splitting a program does not stop the C compiler from inlining them.
 * Copies may call further small functions; the total stays below half of the
 * part's own code. */
static bool copy_refs_ok(const BcModule *mod, const EmitCOptions *opts,
                         const bool *copied, const BcFunction *fn) {
    uint32_t pc;
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        uint32_t callee = UINT32_MAX;
        switch ((BcOp)ins->op) {
        case BC_CALL:
        case BC_PUSH_FN:
        case BC_SPAWN:
        case BC_MAKE_CLOSURE:
            callee = ins->operand;
            break;
        default:
            break;
        }
        if (callee < mod->nfuncs &&
            (mod->funcs[callee].flags & BC_FUNC_EXTERN) == 0 &&
            !c_defined_here(mod, opts, callee) && !copied[callee] &&
            (opts->shared == NULL || !opts->shared[callee])) {
            return false;
        }
    }
    return true;
}

static bool emit_inline_copies(CFn *c, Buf *b, const EmitCOptions *opts,
                               CNames *names, bool *copied) {
    const BcModule *mod = c->mod;
    uint64_t room = 0;
    int level;
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        if (c_defined_here(mod, opts, i)) {
            room += mod->funcs[i].code_len / 2u;
        }
    }
    for (level = 0; level < 2; level++) {
        size_t from = b->len;
        for (i = 0; i < mod->nfuncs; i++) {
            const BcFunction *fn = &mod->funcs[i];
            if (!names->used[CN_FN][i] || copied[i] ||
                (fn->flags & BC_FUNC_EXTERN) != 0 ||
                c_defined_here(mod, opts, i) ||
                fn->code_len > C_COPY_MAX_CODE || fn->code_len > room ||
                !copy_refs_ok(mod, opts, copied, fn)) {
                continue;
            }
            room -= fn->code_len;
            copied[i] = true;
            if (!emit_function(c, b, i, true)) {
                return false;
            }
        }
        c_names_scan(names, b, from);
    }
    return true;
}

/* Emit one part of a split program: its own functions with external linkage,
 * declarations for what they use, and its share of the program-wide support
 * code. */
static bool emit_module_part(const BcModule *mod, const EmitCOptions *opts,
                             CFn *c, Buf *b, const char **err) {
    Buf support;
    Buf bodies;
    CNames names;
    bool *copied = (bool *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                                  sizeof(bool));
    size_t mark;
    bool ok = copied != NULL && c_names_init(&names, mod);
    uint32_t i;
    if (!ok) {
        free(copied);
        *err = "out of memory emitting C";
        return false;
    }
    buf_init(&support);
    buf_init(&bodies);
    for (i = 0; ok && i < mod->nfuncs; i++) {
        if (c_defined_here(mod, opts, i)) {
            names.used[CN_FN][i] = true;
            ok = emit_function(c, &bodies, i,
                               c_function_is_static(opts, NULL, i));
        }
    }
    ok = ok && emit_export_wrappers(&bodies, mod, opts, err);
    if (ok && opts->emit_main) {
        emit_entry(&bodies, mod, opts->trap_frames, false);
    }
    c_names_scan(&names, &bodies, 0);
    if (ok && opts->copy_small) {
        ok = emit_inline_copies(c, &bodies, opts, &names, copied);
    }
    ok = ok && emit_closure_support(&support, mod, &names, err) &&
         emit_spawn_support(&support, mod, &names, err) &&
         emit_cb_invoke_helpers(&support, mod, &names, err) &&
         emit_cb_trampolines(&support, mod, &names, err);
    if (ok) {
        Buf decls;
        c_names_scan(&names, &support, 0);
        buf_init(&decls);
        emit_prologue(b, mod);
        ok = emit_globals(&decls, mod, &names, opts->define_globals) &&
             emit_prototypes(&decls, mod, opts, &names, copied, err);
        c_names_scan(&names, &decls, 0);
        /* The C names of FFI structs and callbacks are always declared. */
        mark = b->len;
        ok = ok && emit_c_ffi_decls(b, mod, NULL, err);
        c_names_scan(&names, b, mark);
        b->len = mark;
        c_names_close_types(&names, mod);
        ok = ok && emit_types_and_strings(b, mod, &names, err);
        buf_bytes(b, decls.data, decls.len);
        buf_bytes(b, support.data, support.len);
        buf_bytes(b, bodies.data, bodies.len);
        b->failed = b->failed || decls.failed || support.failed ||
                    bodies.failed;
        buf_free(&decls);
    }
    buf_free(&support);
    buf_free(&bodies);
    c_names_free(&names);
    free(copied);
    return ok;
}

static bool emit_module_impl(const BcModule *mod, const EmitCOptions *opts,
                             Buf *b, const char **err) {
    const char *source_path =
        (opts != NULL && opts->source_path != NULL) ? opts->source_path
                                                   : "<unknown>";
    bool trap_frames = opts != NULL && opts->trap_frames;
    CFn c;
    uint32_t i;
    bool ok;
    if (mod->ntypes < AEGIR_BUILTIN_TYPE_COUNT) {
        *err = "module missing builtin type table";
        return false;
    }
    if (!cfn_init(&c, mod, source_path, trap_frames || module_has_throw(mod),
                  err)) {
        cfn_free(&c);
        return false;
    }
    if (opts != NULL && opts->emit_defs != NULL) {
        ok = emit_module_part(mod, opts, &c, b, err);
        cfn_free(&c);
        return ok && !b->failed;
    }
    emit_prologue(b, mod);
    ok = emit_types_and_strings(b, mod, NULL, err) &&
         emit_globals(b, mod, NULL, true) &&
         emit_prototypes(b, mod, opts, NULL, NULL, err) &&
         emit_closure_support(b, mod, NULL, err) &&
         emit_spawn_support(b, mod, NULL, err) &&
         emit_cb_invoke_helpers(b, mod, NULL, err) &&
         emit_cb_trampolines(b, mod, NULL, err);
    for (i = 0; ok && i < mod->nfuncs; i++) {
        if ((mod->funcs[i].flags & BC_FUNC_EXTERN) == 0) {
            ok = emit_function(&c, b, i, true);
        }
    }
    cfn_free(&c);
    ok = ok && emit_export_wrappers(b, mod, opts, err);
    if (ok) {
        emit_entry(b, mod, trap_frames, true);
    }
    return ok && !b->failed;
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
