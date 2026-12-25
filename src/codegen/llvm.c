#include "codegen/llvm.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen/bc_analysis.h"
#include "common/util.h"
#include "ir/builtins.h"
#include "ir/layout.h"
#include "runtime/rt.h"
#include "sema/sema.h"

typedef struct LBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} LBuf;

static void lb_init(LBuf *b) {
    memset(b, 0, sizeof(*b));
}

static void lb_free(LBuf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static void lb_reserve(LBuf *b, size_t extra) {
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

static void lb_bytes(LBuf *b, const void *data, size_t len) {
    if (len == 0 || b->failed) {
        return;
    }
    lb_reserve(b, len);
    if (b->failed) {
        return;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

static void lb_str(LBuf *b, const char *s) {
    lb_bytes(b, s, strlen(s));
}

static void copy_cstr(char *dst, size_t cap, const char *src) {
    size_t n = src != NULL ? strlen(src) : 0;
    if (cap == 0) {
        return;
    }
    if (n >= cap) {
        n = cap - 1u;
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static void lb_fmt(LBuf *b, const char *fmt, ...) AEGIR_PRINTF_FMT(2, 3);
static void lb_fmt(LBuf *b, const char *fmt, ...) {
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
    lb_reserve(b, (size_t)n);
    if (!b->failed) {
        (void)vsnprintf(b->data + b->len, (size_t)n + 1u, fmt, copy);
        b->len += (size_t)n;
    }
    va_end(copy);
}

/* Emit a LLVM string literal body (without surrounding quotes); every byte is
 * hex-escaped so the result is independent of locale and printable range. */
static void lb_llvm_bytes(LBuf *b, const uint8_t *data, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        lb_fmt(b, "\\%02x", (unsigned)data[i]);
    }
}

/* Deterministic c-string constant bytes (NUL terminated). */
static void lb_cstr_escaped(LBuf *b, const char *s) {
    size_t i;
    size_t n = s != NULL ? strlen(s) : 0;
    for (i = 0; i < n; i++) {
        lb_fmt(b, "\\%02x", (unsigned)(unsigned char)s[i]);
    }
    lb_str(b, "\\00");
}

static void lb_dwarf_string(LBuf *b, const uint8_t *data, size_t len) {
    size_t i;
    lb_str(b, "\"");
    for (i = 0; i < len; i++) {
        unsigned char c = data[i];
        if (c == '"' || c == '\\') {
            lb_fmt(b, "\\%c", (unsigned)c);
        } else if (c >= 0x20u && c < 0x7fu) {
            lb_bytes(b, &c, 1);
        } else {
            lb_str(b, "?");
        }
    }
    lb_str(b, "\"");
}

typedef struct LlvmClosureInfo {
    bool used;
    uint32_t ncap;
    TypeId ftype;
    uint32_t nexp;
    uint32_t env_size;
    uint32_t env_align;
    uint32_t *env_offsets;
} LlvmClosureInfo;

typedef struct LlvmCtx {
    const BcModule *mod;
    const EmitLlvmOptions *opts;
    bool split;
    bool emit_main;
    bool define_globals;
    const bool *emit_defs;
    uint32_t *tid;
    LBuf *body;
    TypeLayout *layouts;
    bool *recursive;
    uint32_t slot_size;
    uint32_t max_depth;
    bool trap_frames;
    bool track_frames;
    LlvmClosureInfo *closures;
    const char *source_path;
    uint32_t next_tmp;
    LBuf *dbg_buf;
    uint32_t next_mdid;
    uint32_t cur_sub_mdid;
    uint32_t cur_sub_line;
} LlvmCtx;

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

static void slot_ptr(LlvmCtx *ctx, uint32_t slot, char *out, size_t cap);
static void slot_load(LlvmCtx *ctx, uint32_t slot, TypeId ty, char *out,
                      size_t cap);
static void slot_store(LlvmCtx *ctx, uint32_t slot, TypeId ty,
                       const char *val);

/* Value representation type for a stack slot, local, field, or function
 * parameter (non-reference). Writes a short type spelling. */
static bool llvm_value_type(const LlvmCtx *ctx, TypeId id, char *out,
                            size_t cap) {
    TypeKind k;
    if (id == TID_VOID) {
        (void)snprintf(out, cap, "void");
        return true;
    }
    if ((size_t)id < (size_t)ctx->mod->ntypes) {
        k = (TypeKind)ctx->mod->types[id].kind;
        switch (k) {
        case TY_VOID: (void)snprintf(out, cap, "void"); return true;
        case TY_BOOL: (void)snprintf(out, cap, "i8"); return true;
        case TY_I32: case TY_U32: (void)snprintf(out, cap, "i32"); return true;
        case TY_I64: case TY_U64: (void)snprintf(out, cap, "i64"); return true;
        case TY_F32: (void)snprintf(out, cap, "float"); return true;
        case TY_F64: (void)snprintf(out, cap, "double"); return true;
        case TY_STR: (void)snprintf(out, cap, "%%ag_str"); return true;
        case TY_SLICE_SHARED:
        case TY_SLICE_MUT: (void)snprintf(out, cap, "%%ag_slice"); return true;
        case TY_FN: (void)snprintf(out, cap, "%%ag_fn"); return true;
        case TY_FN_PTR: (void)snprintf(out, cap, "ptr"); return true;
        case TY_CTOR: (void)snprintf(out, cap, "ptr"); return true;
        case TY_STRUCT:
        case TY_ENUM:
        case TY_ARRAY:
            if (ctx->recursive != NULL && ctx->recursive[id]) {
                (void)snprintf(out, cap, "ptr");
            } else {
                (void)snprintf(out, cap, "%%ag_ty_%u", (unsigned)id);
            }
            return true;
        default:
            (void)snprintf(out, cap, "ptr");
            return true;
        }
    }
    (void)snprintf(out, cap, "i32");
    return true;
}

static bool llvm_param_type(const LlvmCtx *ctx, TypeId id, char *out,
                            size_t cap) {
    if (is_ref_kind(ctx->mod, id)) {
        (void)snprintf(out, cap, "ptr");
        return true;
    }
    return llvm_value_type(ctx, id, out, cap);
}

static bool enum_union_info(const BcModule *mod, TypeId id, uint32_t *out_off,
                            uint32_t *out_size) {
    const BcTypeDef *td;
    uint64_t union_size = 0;
    uint64_t union_align = 1;
    uint64_t payload_off;
    uint32_t i;
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    if (td->kind != (uint32_t)TY_ENUM) {
        return false;
    }
    for (i = 0; i < td->nvariants; i++) {
        const BcVariantDef *vd = &td->variants[i];
        uint64_t voff = 0;
        uint64_t valign = 1;
        uint32_t j;
        uint64_t vsize;
        if (vd->nfields == 0) {
            if (union_size < 1u) {
                union_size = 1u;
            }
            continue;
        }
        for (j = 0; j < vd->nfields; j++) {
            TypeLayout fl;
            uint64_t aligned;
            if (!layout_type(mod, vd->field_types[j], &fl)) {
                return false;
            }
            aligned = (voff + fl.align - 1u) / fl.align * fl.align;
            voff = aligned + fl.size;
            if (fl.align > valign) {
                valign = fl.align;
            }
        }
        vsize = (voff + valign - 1u) / valign * valign;
        if (vsize > union_size) {
            union_size = vsize;
        }
        if (valign > union_align) {
            union_align = valign;
        }
    }
    payload_off = (4u + union_align - 1u) / union_align * union_align;
    if (out_off != NULL) {
        *out_off = (uint32_t)payload_off;
    }
    if (out_size != NULL) {
        *out_size = (uint32_t)union_size;
    }
    return true;
}

static bool variant_field_offset(const BcModule *mod, TypeId id,
                                 uint32_t variant, uint32_t field,
                                 uint32_t *out_offset, TypeLayout *out_type) {
    const BcTypeDef *td;
    const BcVariantDef *vd;
    uint64_t off = 0;
    uint32_t union_off = 0;
    uint32_t i;
    if ((size_t)id >= (size_t)mod->ntypes || out_offset == NULL) {
        return false;
    }
    td = &mod->types[id];
    if (td->kind != (uint32_t)TY_ENUM || variant >= td->nvariants) {
        return false;
    }
    vd = &td->variants[variant];
    if (field >= vd->nfields) {
        return false;
    }
    if (!enum_union_info(mod, id, &union_off, NULL)) {
        return false;
    }
    for (i = 0; i <= field; i++) {
        TypeLayout fl;
        uint64_t aligned;
        if (!layout_type(mod, vd->field_types[i], &fl)) {
            return false;
        }
        aligned = (off + fl.align - 1u) / fl.align * fl.align;
        if (i == field) {
            *out_offset = (uint32_t)(union_off + aligned);
            if (out_type != NULL) {
                *out_type = fl;
            }
            return true;
        }
        off = aligned + fl.size;
    }
    return false;
}

/* Structural size/alignment for a list of parameter/field types, used for
 * spawn argument structs (mirrors layout_body_struct). */
static bool struct_layout_of_types(const BcModule *mod, const TypeId *types,
                                   uint32_t n, uint32_t *out_size,
                                   uint32_t *out_align) {
    uint64_t off = 0;
    uint64_t max_align = 1;
    uint32_t i;
    for (i = 0; i < n; i++) {
        TypeLayout fl;
        uint64_t aligned;
        TypeId tid = types[i];
        if (is_ref_kind(mod, tid)) {
            fl.size = AEGIR_LAYOUT_PTR_SIZE;
            fl.align = AEGIR_LAYOUT_PTR_SIZE;
        } else if (!layout_type(mod, tid, &fl)) {
            return false;
        }
        aligned = (off + fl.align - 1u) / fl.align * fl.align;
        off = aligned + fl.size;
        if (fl.align > max_align) {
            max_align = fl.align;
        }
    }
    off = (off + max_align - 1u) / max_align * max_align;
    *out_size = (uint32_t)(off == 0 ? 1u : off);
    *out_align = (uint32_t)max_align;
    return true;
}

/* Field offsets and total size for a C-layout struct whose fields are the
 * given value types (used for closure environment structs). */
static bool field_offsets_of_types(const BcModule *mod, const TypeId *types,
                                   uint32_t n, uint32_t *out_offsets,
                                   uint32_t *out_size, uint32_t *out_align) {
    uint64_t off = 0;
    uint64_t max_align = 1;
    uint32_t i;
    for (i = 0; i < n; i++) {
        TypeLayout fl;
        uint64_t aligned;
        TypeId tid = types[i];
        if (is_ref_kind(mod, tid)) {
            fl.size = AEGIR_LAYOUT_PTR_SIZE;
            fl.align = AEGIR_LAYOUT_PTR_SIZE;
        } else if (!layout_type(mod, tid, &fl)) {
            return false;
        }
        aligned = (off + fl.align - 1u) / fl.align * fl.align;
        if (out_offsets != NULL) {
            out_offsets[i] = (uint32_t)aligned;
        }
        off = aligned + fl.size;
        if (fl.align > max_align) {
            max_align = fl.align;
        }
    }
    off = (off + max_align - 1u) / max_align * max_align;
    if (out_size != NULL) {
        *out_size = (uint32_t)(off == 0 ? 1u : off);
    }
    if (out_align != NULL) {
        *out_align = (uint32_t)max_align;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* C ABI lowering for the LLVM direct backend                         */
/*                                                                    */
/* LLVM's IR calling convention for aggregates is not the platform C   */
/* ABI (it passes/returns aggregate fields individually). The direct   */
/* backend therefore classifies aggregates like the SysV x86-64 C ABI */
/* (and the equivalent small-aggregate split used by the compiler ABI) */
/* and emits coerced scalar register arguments/returns, byval pointers */
/* for memory-class parameters, and sret pointers for memory-class     */
/* returns. This matches clang's C ABI IR for clang-compiled FFI code. */
/* ------------------------------------------------------------------ */

typedef enum LlvmAbiKind {
    LLVM_ABI_DIRECT = 0,
    LLVM_ABI_SMALL,
    LLVM_ABI_MEMORY
} LlvmAbiKind;

typedef struct LlvmAbiInfo {
    LlvmAbiKind kind;
    TypeLayout layout;
    uint32_t neight;
    char cls[2]; /* 1 = INTEGER, 2 = SSE */
} LlvmAbiInfo;

typedef struct LlvmArg {
    char type[48];
    char attr[80];
    char val[48];
} LlvmArg;

static bool abi_is_aggregate_kind(const BcModule *mod, TypeId id,
                                  TypeKind *out_kind) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    *out_kind = (TypeKind)mod->types[id].kind;
    switch (*out_kind) {
    case TY_STR:
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
    case TY_STRUCT:
    case TY_ENUM:
    case TY_ARRAY:
        return true;
    default:
        return false;
    }
}

static void abi_merge_class(char cls[2], uint64_t byte_off, bool is_sse) {
    uint32_t eb;
    char c = is_sse ? 2 : 1;
    if (byte_off >= 16u) {
        return;
    }
    eb = (uint32_t)(byte_off / 8u);
    if (cls[eb] == 0u) {
        cls[eb] = c;
    } else if (cls[eb] == 1u || c == 1) {
        cls[eb] = 1u;
    } else {
        cls[eb] = 2u;
    }
}

static bool abi_classify_type(const BcModule *mod, TypeId id, uint64_t base,
                              char cls[2]) {
    const BcTypeDef *td;
    TypeKind k;
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    k = (TypeKind)td->kind;
    if ((k == TY_STRUCT || k == TY_ENUM) &&
        layout_type_is_recursive(mod, id)) {
        abi_merge_class(cls, base, false);
        return true;
    }
    switch (k) {
    case TY_BOOL:
    case TY_I32:
    case TY_I64:
    case TY_U32:
    case TY_U64:
    case TY_PTR:
    case TY_PTR_MUT:
    case TY_REF_SHARED:
    case TY_REF_MUT:
    case TY_FN_PTR:
    case TY_CHAN:
    case TY_MUTEX:
    case TY_ATOMIC:
    case TY_THREAD:
    case TY_BUF:
        abi_merge_class(cls, base, false);
        return true;
    case TY_F32:
    case TY_F64:
        abi_merge_class(cls, base, true);
        return true;
    case TY_STR:
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
    case TY_FN:
        abi_merge_class(cls, base, false);
        abi_merge_class(cls, base + 8u, false);
        return true;
    case TY_STRUCT: {
        uint32_t j;
        if (td->nfields > 0 && td->field_types == NULL) {
            return false;
        }
        for (j = 0; j < td->nfields; j++) {
            uint32_t foff = 0;
            if (!layout_struct_field(mod, id, j, &foff, NULL)) {
                return false;
            }
            if (!abi_classify_type(mod, td->field_types[j],
                                   base + (uint64_t)foff, cls)) {
                return false;
            }
        }
        return true;
    }
    case TY_ARRAY: {
        TypeLayout el;
        uint32_t i;
        if (!layout_type(mod, td->base, &el)) {
            return false;
        }
        for (i = 0; i < td->array_len; i++) {
            if (!abi_classify_type(mod, td->base,
                                   base + (uint64_t)i * el.size, cls)) {
                return false;
            }
        }
        return true;
    }
    case TY_ENUM: {
        TypeLayout tl;
        if (!layout_type(mod, id, &tl)) {
            return false;
        }
        abi_merge_class(cls, base, false);
        if (tl.size > 8u) {
            abi_merge_class(cls, base + 8u, false);
        }
        return true;
    }
    default:
        return false;
    }
}

static bool llvm_abi_info(const BcModule *mod, TypeId id, LlvmAbiInfo *out) {
    TypeKind k = TY_VOID;
    memset(out, 0, sizeof(*out));
    out->kind = LLVM_ABI_DIRECT;
    if (id == TID_VOID || mod == NULL ||
        (size_t)id >= (size_t)mod->ntypes) {
        out->layout.size = 0;
        out->layout.align = 1;
        return true;
    }
    if (!abi_is_aggregate_kind(mod, id, &k)) {
        if (!layout_type(mod, id, &out->layout)) {
            out->layout.size = 8;
            out->layout.align = 8;
        }
        return true;
    }
    if ((k == TY_STRUCT || k == TY_ENUM) &&
        layout_type_is_recursive(mod, id)) {
        out->kind = LLVM_ABI_DIRECT;
        out->layout.size = AEGIR_LAYOUT_PTR_SIZE;
        out->layout.align = AEGIR_LAYOUT_PTR_SIZE;
        return true;
    }
    if (!layout_type(mod, id, &out->layout)) {
        return false;
    }
    if (out->layout.size > 16u) {
        out->kind = LLVM_ABI_MEMORY;
        return true;
    }
    if (!abi_classify_type(mod, id, 0, out->cls)) {
        return false;
    }
    out->neight = (out->layout.size + 7u) / 8u;
    if (out->neight == 0u) {
        out->neight = 1u;
    }
    if (out->neight > 2u) {
        out->kind = LLVM_ABI_MEMORY;
        return true;
    }
    {
        uint32_t i;
        for (i = 0; i < out->neight; i++) {
            if (out->cls[i] == 0u) {
                out->cls[i] = 1u;
            }
        }
    }
    out->kind = LLVM_ABI_SMALL;
    return true;
}

static void abi_scalar_type_text(char c, char *out, size_t cap) {
    copy_cstr(out, cap, c == 2 ? "double" : "i64");
}

static void abi_small_return_type(const LlvmAbiInfo *info, char *out,
                                  size_t cap) {
    char a[16];
    char b[16];
    if (info->neight <= 1u) {
        abi_scalar_type_text(info->cls[0], out, cap);
        return;
    }
    abi_scalar_type_text(info->cls[0], a, sizeof(a));
    abi_scalar_type_text(info->cls[1], b, sizeof(b));
    (void)snprintf(out, cap, "{ %s, %s }", a, b);
}

static void abi_aggregate_llvm_type(const LlvmCtx *ctx, TypeId id, char *out,
                                    size_t cap) {
    if ((size_t)id < (size_t)ctx->mod->ntypes) {
        TypeKind k = (TypeKind)ctx->mod->types[id].kind;
        if (k == TY_STR) {
            (void)snprintf(out, cap, "%%ag_str");
            return;
        }
        if (k == TY_SLICE_SHARED || k == TY_SLICE_MUT) {
            (void)snprintf(out, cap, "%%ag_slice");
            return;
        }
    }
    (void)snprintf(out, cap, "%%ag_ty_%u", (unsigned)id);
}

static bool abi_c_return_type(const LlvmCtx *ctx, TypeId ret_type,
                              LlvmAbiInfo *info_out, char *out, size_t cap) {
    LlvmAbiInfo info;
    if (!llvm_abi_info(ctx->mod, ret_type, &info)) {
        return false;
    }
    if (info_out != NULL) {
        *info_out = info;
    }
    if (ret_type == TID_VOID) {
        (void)snprintf(out, cap, "void");
        return true;
    }
    switch (info.kind) {
    case LLVM_ABI_DIRECT:
        (void)llvm_value_type(ctx, ret_type, out, cap);
        break;
    case LLVM_ABI_SMALL:
        abi_small_return_type(&info, out, cap);
        break;
    case LLVM_ABI_MEMORY:
        (void)snprintf(out, cap, "void");
        break;
    }
    return true;
}

static bool emit_c_abi_param_list(const LlvmCtx *ctx, LBuf *b,
                                  const TypeId *types, uint32_t n,
                                  TypeId ret_type, const char *prefix,
                                  bool with_names, const char **err) {
    LlvmAbiInfo ret_info;
    char ret_ty[64];
    bool first = true;
    uint32_t j;
    if (!abi_c_return_type(ctx, ret_type, &ret_info, ret_ty, sizeof(ret_ty))) {
        *err = "invalid C ABI return type";
        return false;
    }
    if (ret_type != TID_VOID && ret_info.kind == LLVM_ABI_MEMORY) {
        char agg[48];
        abi_aggregate_llvm_type(ctx, ret_type, agg, sizeof(agg));
        if (with_names) {
            lb_fmt(b, "ptr sret(%s) align %u %%ag_sret", agg,
                   (unsigned)ret_info.layout.align);
        } else {
            lb_fmt(b, "ptr sret(%s) align %u", agg,
                   (unsigned)ret_info.layout.align);
        }
        first = false;
    }
    for (j = 0; j < n; j++) {
        LlvmAbiInfo pi;
        if (!llvm_abi_info(ctx->mod, types[j], &pi)) {
            *err = "invalid C ABI parameter type";
            return false;
        }
        if (pi.kind == LLVM_ABI_DIRECT) {
            char pt[48];
            (void)llvm_param_type(ctx, types[j], pt, sizeof(pt));
            if (!first) {
                lb_str(b, ", ");
            }
            if (with_names) {
                lb_fmt(b, "%s %%%s%u", pt, prefix, (unsigned)j);
            } else {
                lb_str(b, pt);
            }
            first = false;
        } else if (pi.kind == LLVM_ABI_SMALL) {
            uint32_t k;
            for (k = 0; k < pi.neight; k++) {
                char st[16];
                abi_scalar_type_text(pi.cls[k], st, sizeof(st));
                if (!first) {
                    lb_str(b, ", ");
                }
                if (with_names) {
                    lb_fmt(b, "%s %%%s%u_%u", st, prefix, (unsigned)j,
                           (unsigned)k);
                } else {
                    lb_str(b, st);
                }
                first = false;
            }
        } else {
            char agg[48];
            abi_aggregate_llvm_type(ctx, types[j], agg, sizeof(agg));
            if (!first) {
                lb_str(b, ", ");
            }
            if (with_names) {
                lb_fmt(b, "ptr byval(%s) align %u %%%s%u", agg,
                       (unsigned)pi.layout.align, prefix, (unsigned)j);
            } else {
                lb_fmt(b, "ptr byval(%s) align %u", agg,
                       (unsigned)pi.layout.align);
            }
            first = false;
        }
    }
    return true;
}

static bool llvm_arg_push(LlvmArg **args, uint32_t *n, uint32_t *cap,
                          const char *type, const char *attr,
                          const char *val) {
    if (*n == *cap) {
        uint32_t new_cap = *cap == 0 ? 8u : *cap * 2u;
        LlvmArg *tmp = (LlvmArg *)realloc(*args,
                                          (size_t)new_cap * sizeof(LlvmArg));
        if (tmp == NULL) {
            return false;
        }
        *args = tmp;
        *cap = new_cap;
    }
    copy_cstr((*args)[*n].type, sizeof((*args)[*n].type), type);
    copy_cstr((*args)[*n].attr, sizeof((*args)[*n].attr),
              attr != NULL ? attr : "");
    copy_cstr((*args)[*n].val, sizeof((*args)[*n].val), val);
    (*n)++;
    return true;
}

static void emit_llvm_arg_list(LBuf *b, const LlvmArg *args, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (i > 0) {
            lb_str(b, ", ");
        }
        lb_str(b, args[i].type);
        if (args[i].attr[0] != '\0') {
            lb_str(b, " ");
            lb_str(b, args[i].attr);
        }
        lb_str(b, " ");
        lb_str(b, args[i].val);
    }
}

static bool emit_abi_extract_small(const LlvmAbiInfo *info, LBuf *b,
                                   uint32_t *tmp, const char *mem_ptr,
                                   char vals[2][32]) {
    uint32_t k;
    for (k = 0; k < info->neight; k++) {
        uint32_t p = *tmp;
        uint32_t l;
        (*tmp)++;
        lb_fmt(b, "  %%t%u = getelementptr i8, ptr %s, i64 %llu\n",
               (unsigned)p, mem_ptr,
               (unsigned long long)k * (unsigned long long)AEGIR_LAYOUT_I64_SIZE);
        l = *tmp;
        (*tmp)++;
        lb_fmt(b, "  %%t%u = load i64, ptr %%t%u, align 1\n", (unsigned)l,
               (unsigned)p);
        if (info->cls[k] == 2u) {
            uint32_t d = *tmp;
            (*tmp)++;
            lb_fmt(b, "  %%t%u = bitcast i64 %%t%u to double\n",
                   (unsigned)d, (unsigned)l);
            (void)snprintf(vals[k], 32, "%%t%u", (unsigned)d);
        } else {
            (void)snprintf(vals[k], 32, "%%t%u", (unsigned)l);
        }
    }
    return true;
}

static bool emit_abi_store_small_values(const LlvmAbiInfo *info, LBuf *b,
                                        uint32_t *tmp, const char *mem_ptr,
                                        const char *const vals[2]) {
    uint32_t k;
    for (k = 0; k < info->neight; k++) {
        uint32_t p = *tmp;
        (*tmp)++;
        lb_fmt(b, "  %%t%u = getelementptr i8, ptr %s, i64 %llu\n",
               (unsigned)p, mem_ptr,
               (unsigned long long)k * (unsigned long long)AEGIR_LAYOUT_I64_SIZE);
        if (info->cls[k] == 2u) {
            uint32_t d = *tmp;
            (*tmp)++;
            lb_fmt(b, "  %%t%u = bitcast double %s to i64\n", (unsigned)d,
                   vals[k]);
            lb_fmt(b, "  store i64 %%t%u, ptr %%t%u, align 1\n",
                   (unsigned)d, (unsigned)p);
        } else {
            lb_fmt(b, "  store i64 %s, ptr %%t%u, align 1\n", vals[k],
                   (unsigned)p);
        }
    }
    return true;
}

static bool emit_abi_return_components(const LlvmAbiInfo *info, LBuf *b,
                                       uint32_t *tmp, const char *retval,
                                       const char *ret_ty_text,
                                       char vals[2][32]) {
    if (info->neight <= 1u) {
        copy_cstr(vals[0], 32, retval);
        return true;
    }
    {
        uint32_t e0 = *tmp;
        uint32_t e1;
        (*tmp)++;
        e1 = *tmp;
        (*tmp)++;
        lb_fmt(b, "  %%t%u = extractvalue %s %s, 0\n", (unsigned)e0,
               ret_ty_text, retval);
        lb_fmt(b, "  %%t%u = extractvalue %s %s, 1\n", (unsigned)e1,
               ret_ty_text, retval);
        (void)snprintf(vals[0], 32, "%%t%u", (unsigned)e0);
        (void)snprintf(vals[1], 32, "%%t%u", (unsigned)e1);
    }
    return true;
}

static bool emit_abi_build_small_return(const LlvmAbiInfo *info, LBuf *b,
                                        uint32_t *tmp, char vals[2][32],
                                        char *out, size_t cap) {
    char rt[64];
    char t0[16];
    char t1[16];
    uint32_t a;
    uint32_t c;
    if (info->neight <= 1u) {
        copy_cstr(out, cap, vals[0]);
        return true;
    }
    abi_small_return_type(info, rt, sizeof(rt));
    abi_scalar_type_text(info->cls[0], t0, sizeof(t0));
    abi_scalar_type_text(info->cls[1], t1, sizeof(t1));
    a = *tmp;
    (*tmp)++;
    lb_fmt(b, "  %%t%u = insertvalue %s zeroinitializer, %s %s, 0\n",
           (unsigned)a, rt, t0, vals[0]);
    c = *tmp;
    (*tmp)++;
    lb_fmt(b, "  %%t%u = insertvalue %s %%t%u, %s %s, 1\n", (unsigned)c, rt,
           (unsigned)a, t1, vals[1]);
    (void)snprintf(out, cap, "%%t%u", (unsigned)c);
    return true;
}

static bool build_c_abi_args_from_slots(LlvmCtx *ctx, LBuf *b,
                                        const TypeId *types, uint32_t n,
                                        uint32_t base_slot,
                                        LlvmArg **out_args, uint32_t *out_n,
                                        const char **err) {
    LlvmArg *args = NULL;
    uint32_t an = 0;
    uint32_t ac = 0;
    uint32_t j;
    for (j = 0; j < n; j++) {
        LlvmAbiInfo info;
        if (!llvm_abi_info(ctx->mod, types[j], &info)) {
            free(args);
            *err = "invalid C ABI parameter type";
            return false;
        }
        if (info.kind == LLVM_ABI_DIRECT) {
            char pty[48];
            char val[32];
            (void)llvm_param_type(ctx, types[j], pty, sizeof(pty));
            slot_load(ctx, base_slot + j, types[j], val, sizeof(val));
            if (!llvm_arg_push(&args, &an, &ac, pty, "", val)) {
                free(args);
                *err = "out of memory emitting C ABI call";
                return false;
            }
        } else if (info.kind == LLVM_ABI_SMALL) {
            char addr[32];
            char vals[2][32];
            uint32_t k;
            slot_ptr(ctx, base_slot + j, addr, sizeof(addr));
            emit_abi_extract_small(&info, b, &ctx->next_tmp, addr, vals);
            for (k = 0; k < info.neight; k++) {
                char st[16];
                abi_scalar_type_text(info.cls[k], st, sizeof(st));
                if (!llvm_arg_push(&args, &an, &ac, st, "", vals[k])) {
                    free(args);
                    *err = "out of memory emitting C ABI call";
                    return false;
                }
            }
        } else {
            char addr[32];
            char agg[48];
            char attr[80];
            slot_ptr(ctx, base_slot + j, addr, sizeof(addr));
            abi_aggregate_llvm_type(ctx, types[j], agg, sizeof(agg));
            (void)snprintf(attr, sizeof(attr), "byval(%s) align %u", agg,
                           (unsigned)info.layout.align);
            if (!llvm_arg_push(&args, &an, &ac, "ptr", attr, addr)) {
                free(args);
                *err = "out of memory emitting C ABI call";
                return false;
            }
        }
    }
    *out_args = args;
    *out_n = an;
    return true;
}

static bool emit_c_abi_call_in_body(LlvmCtx *ctx, LBuf *b,
                                    const TypeId *param_types,
                                    uint32_t nparams, TypeId ret_type,
                                    const char *callee_expr,
                                    uint32_t arg_base_slot,
                                    uint32_t result_slot,
                                    const char **err) {
    LlvmAbiInfo ret_info;
    char ret_ty[64];
    LlvmArg *args = NULL;
    uint32_t an = 0;
    uint32_t ac = 0;
    LlvmArg *pargs = NULL;
    uint32_t pn = 0;
    uint32_t i;
    if (!abi_c_return_type(ctx, ret_type, &ret_info, ret_ty, sizeof(ret_ty))) {
        *err = "invalid C ABI return type";
        return false;
    }
    if (ret_type != TID_VOID && ret_info.kind == LLVM_ABI_MEMORY) {
        char agg[48];
        char attr[80];
        char addr[32];
        abi_aggregate_llvm_type(ctx, ret_type, agg, sizeof(agg));
        (void)snprintf(attr, sizeof(attr), "sret(%s) align %u", agg,
                       (unsigned)ret_info.layout.align);
        slot_ptr(ctx, result_slot, addr, sizeof(addr));
        if (!llvm_arg_push(&args, &an, &ac, "ptr", attr, addr)) {
            *err = "out of memory emitting C ABI call";
            return false;
        }
    }
    if (!build_c_abi_args_from_slots(ctx, b, param_types, nparams,
                                     arg_base_slot, &pargs, &pn, err)) {
        free(args);
        return false;
    }
    for (i = 0; i < pn; i++) {
        if (!llvm_arg_push(&args, &an, &ac, pargs[i].type, pargs[i].attr,
                           pargs[i].val)) {
            free(pargs);
            free(args);
            *err = "out of memory emitting C ABI call";
            return false;
        }
    }
    free(pargs);
    if (ret_type == TID_VOID || ret_info.kind == LLVM_ABI_MEMORY) {
        lb_fmt(b, "  call void %s(", callee_expr);
        emit_llvm_arg_list(b, args, an);
        lb_str(b, ")\n");
    } else {
        uint32_t rid = ctx->next_tmp++;
        char resname[32];
        lb_fmt(b, "  %%t%u = call %s %s(", (unsigned)rid, ret_ty,
               callee_expr);
        emit_llvm_arg_list(b, args, an);
        lb_str(b, ")\n");
        (void)snprintf(resname, sizeof(resname), "%%t%u", (unsigned)rid);
        if (ret_info.kind == LLVM_ABI_DIRECT) {
            slot_store(ctx, result_slot, ret_type, resname);
        } else {
            char vals[2][32];
            const char *vp[2];
            char addr[32];
            emit_abi_return_components(&ret_info, b, &ctx->next_tmp, resname,
                                       ret_ty, vals);
            vp[0] = vals[0];
            vp[1] = vals[1];
            slot_ptr(ctx, result_slot, addr, sizeof(addr));
            emit_abi_store_small_values(&ret_info, b, &ctx->next_tmp, addr,
                                        vp);
        }
    }
    free(args);
    return true;
}

/* ------------------------------------------------------------------ */
/* Fixed runtime/toolchain declarations and internal helper definitions */
/* ------------------------------------------------------------------ */

static void emit_runtime_decls(LBuf *b) {
    lb_str(b,
        
                "; Runtime ABI declarations (Aegir runtime ABI 7)\n"
        "declare void @rt_trap(i32) noreturn\n"
        "declare void @rt_trap_detail(i32, ptr) noreturn\n"
        "declare i8 @rt_write_stdout(ptr, i64)\n"
        "declare i8 @rt_write_stderr(ptr, i64)\n"
        "declare void @rt_print_i32(i32)\n"
        "declare void @rt_print_i64(i64)\n"
        "declare void @rt_print_u32(i32)\n"
        "declare void @rt_print_u64(i64)\n"
        "declare void @rt_print_str(ptr, i32)\n"
        "declare void @rt_print_bool(i8)\n"
        "declare void @rt_print_f32(float)\n"
        "declare void @rt_print_f64(double)\n"
        "declare void @rt_print_nl()\n"
        "declare ptr @rt_alloc_checked(i64)\n"
        "declare void @rt_free(ptr)\n"
        "declare ptr @rt_box_alloc(i64)\n"
        "declare ptr @rt_box_alloc_owned(i64)\n"
        "declare void @rt_box_free(ptr)\n"
        "declare ptr @rt_slice_alloc(i64, i64)\n"
        "declare ptr @rt_ptr_add(ptr, i64, i64)\n"
        "declare void @rt_ptr_check(ptr)\n"
        "declare ptr @rt_chan_create_typed(i32, i32)\n"
        "declare i8 @rt_chan_send_bytes(ptr, ptr)\n"
        "declare i8 @rt_chan_recv_bytes(ptr, ptr)\n"
        "declare i8 @rt_chan_try_send_bytes(ptr, ptr)\n"
        "declare i8 @rt_chan_try_recv_bytes(ptr, ptr)\n"
        "declare void @rt_chan_close(ptr)\n"
        "declare i8 @rt_chan_is_closed(ptr)\n"
        "declare void @rt_select_begin()\n"
        "declare void @rt_select_add_recv(ptr, ptr)\n"
        "declare void @rt_select_add_send(ptr, ptr)\n"
        "declare void @rt_select_add_closed(ptr)\n"
        "declare void @rt_select_add_default()\n"
        "declare i64 @rt_select_run()\n"
        "declare ptr @rt_mutex_create()\n"
        "declare ptr @rt_mutex_create_payload(i64, ptr)\n"
        "declare void @rt_mutex_lock(ptr)\n"
        "declare void @rt_mutex_unlock(ptr)\n"
        "declare void @rt_mutex_get(ptr, ptr)\n"
        "declare void @rt_mutex_swap(ptr, ptr, ptr)\n"
        "declare void @rt_global_lock()\n"
        "declare void @rt_global_unlock()\n"
        "declare float @rt_atomic_load_f32(ptr)\n"
        "declare void @rt_atomic_store_f32(ptr, float)\n"
        "declare double @rt_atomic_load_f64(ptr)\n"
        "declare void @rt_atomic_store_f64(ptr, double)\n"
        "declare ptr @rt_atomic_create_typed(i64, i32)\n"
        "declare i64 @rt_atomic_load_ord(ptr, i32)\n"
        "declare void @rt_atomic_store_ord(ptr, i64, i32)\n"
        "declare i64 @rt_atomic_add_ord(ptr, i64, i32)\n"
        "declare i64 @rt_atomic_cas_ord(ptr, i64, i64, i32)\n"
        "declare void @rt_atomic_fence_ord(i32)\n"
        "declare i8 @rt_atomic_wait(ptr, i64, i64)\n"
        "declare void @rt_atomic_wake_one(ptr)\n"
        "declare void @rt_atomic_wake_all(ptr)\n"
        "declare ptr @rt_thread_spawn(ptr, ptr)\n"
        "declare void @rt_thread_join(ptr)\n"
        "declare void @rt_thread_detach(ptr)\n"
        "declare ptr @rt_task_spawn(ptr, ptr)\n"
        "declare void @rt_task_set_workers(i32)\n"
        "declare i8 @rt_task_cancel(ptr)\n"
        "declare i8 @rt_task_cancelled()\n"
        "declare i8 @rt_task_sleep_ms(i64)\n"
        "declare void @rt_thread_yield()\n"
        "declare void @rt_scope_enter()\n"
        "declare void @rt_scope_track(ptr)\n"
        "declare void @rt_scope_exit()\n"
        "declare ptr @rt_buf_new()\n"
        "declare void @rt_buf_reserve(ptr, i64)\n"
        "declare void @rt_buf_reserve_sized(ptr, i64, i64)\n"
        "declare void @rt_buf_free(ptr)\n"
        "declare void @rt_buf_release(ptr)\n"
        "declare void @rt_buf_get(ptr, i64, ptr, i64)\n"
        "declare void @rt_buf_set(ptr, i64, ptr, i64)\n"
        "declare void @rt_str_slice(ptr, i32, i64, i64, ptr, ptr)\n"
        "declare void @rt_str_concat(ptr, i32, ptr, i32, ptr, ptr)\n"
        "declare void @rt_str_retain(ptr, i32)\n"
        "declare void @rt_str_release(ptr, i32)\n"
        "declare i8 @rt_str_eq(ptr, i32, ptr, i32)\n");
lb_str(b,
        
                "declare i32 @rt_str_cmp(ptr, i32, ptr, i32)\n"
        "declare void @rt_str_from_bool(i8, ptr, ptr)\n"
        "declare void @rt_str_from_i32(i32, ptr, ptr)\n"
        "declare void @rt_str_from_i64(i64, ptr, ptr)\n"
        "declare void @rt_str_from_u32(i32, ptr, ptr)\n"
        "declare void @rt_str_from_u64(i64, ptr, ptr)\n"
        "declare void @rt_str_from_f32(float, ptr, ptr)\n"
        "declare void @rt_str_from_f64(double, ptr, ptr)\n"
        "declare void @rt_str_fmt_bool(i8, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_i32(i32, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_i64(i64, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_u32(i32, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_u64(i64, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_f32(float, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_f64(double, i64, ptr, ptr)\n"
        "declare void @rt_str_fmt_str(ptr, i32, i64, ptr, ptr)\n"
        "declare void @rt_assert(i8)\n"
        "declare void @rt_set_program_args(i32, ptr)\n"
        "declare i32 @rt_arg_count()\n"
        "declare void @rt_arg_at(i32, ptr, ptr)\n"
        "declare i8 @rt_fs_read_file(ptr, i32, ptr, ptr)\n"
        "declare i8 @rt_fs_write_file(ptr, i32, ptr, i32)\n"
        "declare i8 @rt_fs_exists(ptr, i32)\n"
        "declare void @rt_exc_throw_str(i32, ptr, i32)\n"
        "declare void @rt_exc_throw_i64(i32, i64)\n"
        "declare %RtException @rt_exc_take()\n"
        "declare void @rt_exc_clear()\n"
        "declare void @rt_exc_trap_uncaught() noreturn\n"
        "declare i64 @rt_clock_now_ms()\n"
        "declare i64 @rt_timer_after(i64)\n"
        "declare i8 @rt_timer_expired(i64)\n"
        "declare i64 @rt_timer_remaining_ms(i64)\n"
        "declare i8 @rt_timer_wait(i64)\n"
        "declare i8 @rt_task_await_timeout(ptr, i64)\n"
        "declare ptr @rt_raw_alloc(i64)\n"
        "declare void @rt_raw_free(ptr)\n"
        "declare i64 @rt_ptr_addr(ptr)\n"
        "declare ptr @rt_ptr_from_addr(i64)\n"
        "declare i64 @rt_ptr_atomic_load(ptr)\n"
        "declare void @rt_ptr_atomic_store(ptr, i64)\n"
        "declare i64 @rt_ptr_atomic_cas(ptr, i64, i64)\n"
        "declare i64 @rt_ptr_atomic_add(ptr, i64)\n"
        "declare void @rt_thread_allocator_enable()\n"
        "declare void @rt_thread_allocator_reset()\n"
        "declare i8 @rt_thread_allocator_active()\n"
        "declare i64 @rt_thread_alloc_count()\n"
        "declare i64 @rt_thread_alloc_bytes()\n"
        "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)\n"
        "declare { i64, i1 } @llvm.sadd.with.overflow.i64(i64, i64)\n"
        "declare { i64, i1 } @llvm.ssub.with.overflow.i64(i64, i64)\n"
        "declare { i64, i1 } @llvm.smul.with.overflow.i64(i64, i64)\n"
        "@rt_call_depth = external thread_local global i32\n"
        "@rt_frames = external thread_local global [1024 x %RtTrapFrame]\n"
        "@rt_exception_pending = external thread_local global i8\n"
        "@rt_trap_report_frames = external thread_local global i8\n\n");
}

static void emit_helper_defs(LBuf *b, bool track_frames) {
    lb_str(b,
        "define internal float @ag_canon_nan_f32() {\n"
        "entry:\n"
        "  %r = bitcast i32 2143289344 to float\n"
        "  ret float %r\n"
        "}\n\n"
        "define internal double @ag_canon_nan_f64() {\n"
        "entry:\n"
        "  %r = bitcast i64 9221120237041090560 to double\n"
        "  ret double %r\n"
        "}\n\n"
        "define internal void @ag_trap_if(i1 %cond, i32 %code) {\n"
        "entry:\n"
        "  br i1 %cond, label %trap, label %ok\n"
        "trap:\n"
        "  call void @rt_trap(i32 %code)\n"
        "  unreachable\n"
        "ok:\n"
        "  ret void\n"
        "}\n\n"
        "define internal void @ag_throw(i32 %tag, i1 %is_str, ptr %strp, i32 %strlen, i64 %val) {\n"
        "entry:\n"
        "  br i1 %is_str, label %str, label %num\n"
        "str:\n"
        "  call void @rt_exc_throw_str(i32 %tag, ptr %strp, i32 %strlen)\n"
        "  ret void\n"
        "num:\n"
        "  call void @rt_exc_throw_i64(i32 %tag, i64 %val)\n"
        "  ret void\n"
        "}\n\n"
        "define internal i8 @ag_exc_pending() {\n"
        "entry:\n"
        "  %v = load i8, ptr @rt_exception_pending, align 1\n"
        "  ret i8 %v\n"
        "}\n\n"
        "define internal void @ag_buf_info(ptr %buf, ptr %slots_out, ptr %cap_out) {\n"
        "entry:\n"
        "  %nz = icmp ne ptr %buf, null\n"
        "  br i1 %nz, label %has, label %none\n"
        "has:\n"
        "  %slots = load ptr, ptr %buf, align 1\n"
        "  %capaddr = getelementptr i8, ptr %buf, i64 8\n"
        "  %cap = load i64, ptr %capaddr, align 1\n"
        "  store ptr %slots, ptr %slots_out, align 1\n"
        "  store i64 %cap, ptr %cap_out, align 1\n"
        "  ret void\n"
        "none:\n"
        "  store ptr null, ptr %slots_out, align 1\n"
        "  store i64 0, ptr %cap_out, align 1\n"
        "  ret void\n"
        "}\n\n");
    if (track_frames) {
        lb_str(b,
            "define internal void @ag_frame_enter(ptr %func, i32 %flen, ptr %file) {\n"
            "entry:\n"
            "  %depth = load i32, ptr @rt_call_depth, align 4\n"
            "  %bad = icmp uge i32 %depth, 1024\n"
            "  br i1 %bad, label %trap, label %ok\n"
            "trap:\n"
            "  call void @rt_trap(i32 4)\n"
            "  unreachable\n"
            "ok:\n"
            "  %idx = zext i32 %depth to i64\n"
            "  %frame = getelementptr [1024 x %RtTrapFrame], ptr @rt_frames, i64 0, i64 %idx\n"
            "  %p0 = getelementptr i8, ptr %frame, i64 0\n"
            "  store ptr %file, ptr %p0, align 1\n"
            "  %p1 = getelementptr i8, ptr %frame, i64 8\n"
            "  store ptr %func, ptr %p1, align 1\n"
            "  %p2 = getelementptr i8, ptr %frame, i64 16\n"
            "  store i32 %flen, ptr %p2, align 1\n"
            "  %p3 = getelementptr i8, ptr %frame, i64 20\n"
            "  store i32 0, ptr %p3, align 1\n"
            "  %p4 = getelementptr i8, ptr %frame, i64 24\n"
            "  store i32 0, ptr %p4, align 1\n"
            "  %nd = add i32 %depth, 1\n"
            "  store i32 %nd, ptr @rt_call_depth, align 4\n"
            "  ret void\n"
            "}\n\n"
            "define internal void @ag_frame_leave() {\n"
            "entry:\n"
            "  %depth = load i32, ptr @rt_call_depth, align 4\n"
            "  %nz = icmp ugt i32 %depth, 0\n"
            "  %dec = sub i32 %depth, 1\n"
            "  %nd = select i1 %nz, i32 %dec, i32 %depth\n"
            "  store i32 %nd, ptr @rt_call_depth, align 4\n"
            "  ret void\n"
            "}\n\n"
            "define internal void @ag_set_loc(i32 %line, i32 %col) {\n"
            "entry:\n"
            "  %depth = load i32, ptr @rt_call_depth, align 4\n"
            "  %nz = icmp ugt i32 %depth, 0\n"
            "  br i1 %nz, label %upd, label %done\n"
            "upd:\n"
            "  %dec = sub i32 %depth, 1\n"
            "  %idx = zext i32 %dec to i64\n"
            "  %frame = getelementptr [1024 x %RtTrapFrame], ptr @rt_frames, i64 0, i64 %idx\n"
            "  %p3 = getelementptr i8, ptr %frame, i64 20\n"
            "  store i32 %line, ptr %p3, align 1\n"
            "  %p4 = getelementptr i8, ptr %frame, i64 24\n"
            "  store i32 %col, ptr %p4, align 1\n"
            "  br label %done\n"
            "done:\n"
            "  ret void\n"
            "}\n\n");
    }
    lb_str(b,
        
                "; Checked integer arithmetic (traps R0002/R0001 match librt)\n"
        "define internal i32 @ag_chk_add_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %a64 = sext i32 %a to i64\n"
        "  %b64 = sext i32 %b to i64\n"
        "  %r64 = add i64 %a64, %b64\n"
        "  %lo = icmp slt i64 %r64, -2147483648\n"
        "  %hi = icmp sgt i64 %r64, 2147483647\n"
        "  %bad = or i1 %lo, %hi\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = trunc i64 %r64 to i32\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_sub_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %a64 = sext i32 %a to i64\n"
        "  %b64 = sext i32 %b to i64\n"
        "  %r64 = sub i64 %a64, %b64\n"
        "  %lo = icmp slt i64 %r64, -2147483648\n"
        "  %hi = icmp sgt i64 %r64, 2147483647\n"
        "  %bad = or i1 %lo, %hi\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = trunc i64 %r64 to i32\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_mul_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %a64 = sext i32 %a to i64\n"
        "  %b64 = sext i32 %b to i64\n"
        "  %r64 = mul i64 %a64, %b64\n"
        "  %lo = icmp slt i64 %r64, -2147483648\n"
        "  %hi = icmp sgt i64 %r64, 2147483647\n"
        "  %bad = or i1 %lo, %hi\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = trunc i64 %r64 to i32\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_add_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %s = call { i64, i1 } @llvm.sadd.with.overflow.i64(i64 %a, i64 %b)\n"
        "  %r = extractvalue { i64, i1 } %s, 0\n"
        "  %o = extractvalue { i64, i1 } %s, 1\n"
        "  call void @ag_trap_if(i1 %o, i32 3)\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_sub_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %s = call { i64, i1 } @llvm.ssub.with.overflow.i64(i64 %a, i64 %b)\n"
        "  %r = extractvalue { i64, i1 } %s, 0\n"
        "  %o = extractvalue { i64, i1 } %s, 1\n"
        "  call void @ag_trap_if(i1 %o, i32 3)\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_mul_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %s = call { i64, i1 } @llvm.smul.with.overflow.i64(i64 %a, i64 %b)\n"
        "  %r = extractvalue { i64, i1 } %s, 0\n"
        "  %o = extractvalue { i64, i1 } %s, 1\n"
        "  call void @ag_trap_if(i1 %o, i32 3)\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_neg_i32(i32 %a) {\n"
        "entry:\n"
        "  %bad = icmp eq i32 %a, -2147483648\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = sub i32 0, %a\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_neg_i64(i64 %a) {\n"
        "entry:\n"
        "  %bad = icmp eq i64 %a, -9223372036854775808\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = sub i64 0, %a\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_div_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i32 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 1)\n"
        "  %amin = icmp eq i32 %a, -2147483648\n"
        "  %bm1 = icmp eq i32 %b, -1\n"
        "  %ov = and i1 %amin, %bm1\n"
        "  call void @ag_trap_if(i1 %ov, i32 3)\n"
        "  %r = sdiv i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_mod_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i32 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 2)\n"
        "  %amin = icmp eq i32 %a, -2147483648\n"
        "  %bm1 = icmp eq i32 %b, -1\n"
        "  %ov = and i1 %amin, %bm1\n");
lb_str(b,
        
                "  call void @ag_trap_if(i1 %ov, i32 3)\n"
        "  %r = srem i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_div_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i64 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 1)\n"
        "  %amin = icmp eq i64 %a, -9223372036854775808\n"
        "  %bm1 = icmp eq i64 %b, -1\n"
        "  %ov = and i1 %amin, %bm1\n"
        "  call void @ag_trap_if(i1 %ov, i32 3)\n"
        "  %r = sdiv i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_mod_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i64 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 2)\n"
        "  %amin = icmp eq i64 %a, -9223372036854775808\n"
        "  %bm1 = icmp eq i64 %b, -1\n"
        "  %ov = and i1 %amin, %bm1\n"
        "  call void @ag_trap_if(i1 %ov, i32 3)\n"
        "  %r = srem i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_div_u32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i32 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 1)\n"
        "  %r = udiv i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i32 @ag_chk_mod_u32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i32 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 2)\n"
        "  %r = urem i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_div_u64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i64 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 1)\n"
        "  %r = udiv i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i64 @ag_chk_mod_u64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %z = icmp eq i64 %b, 0\n"
        "  call void @ag_trap_if(i1 %z, i32 2)\n"
        "  %r = urem i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_shl_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %neg = icmp slt i32 %b, 0\n"
        "  %big = icmp sge i32 %b, 32\n"
        "  %bad = or i1 %neg, %big\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = shl i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_shl_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %neg = icmp slt i64 %b, 0\n"
        "  %big = icmp sge i64 %b, 64\n"
        "  %bad = or i1 %neg, %big\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = shl i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_shl_u32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %bad = icmp uge i32 %b, 32\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = shl i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_shl_u64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %bad = icmp uge i64 %b, 64\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = shl i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_shr_i32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %neg = icmp slt i32 %b, 0\n"
        "  %big = icmp sge i32 %b, 32\n"
        "  %bad = or i1 %neg, %big\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = ashr i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_shr_i64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %neg = icmp slt i64 %b, 0\n"
        "  %big = icmp sge i64 %b, 64\n"
        "  %bad = or i1 %neg, %big\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = ashr i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_shr_u32(i32 %a, i32 %b) {\n"
        "entry:\n"
        "  %bad = icmp uge i32 %b, 32\n");
lb_str(b,
        
                "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = lshr i32 %a, %b\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_shr_u64(i64 %a, i64 %b) {\n"
        "entry:\n"
        "  %bad = icmp uge i64 %b, 64\n"
        "  call void @ag_trap_if(i1 %bad, i32 3)\n"
        "  %r = lshr i64 %a, %b\n"
        "  ret i64 %r\n"
        "}\n\n");
    /* Floating-point helpers with canonical NaN and IEEE signed-zero/inf
     * division semantics matching rt.h. */
    lb_str(b,
        
                "define internal float @ag_fadd_f32(float %a, float %b) {\n"
        "entry:\n"
        "  %r = fadd float %a, %b\n"
        "  %un = fcmp uno float %r, %r\n"
        "  %nan = call float @ag_canon_nan_f32()\n"
        "  %o = select i1 %un, float %nan, float %r\n"
        "  ret float %o\n"
        "}\n\n"
        "define internal float @ag_fsub_f32(float %a, float %b) {\n"
        "entry:\n"
        "  %r = fsub float %a, %b\n"
        "  %un = fcmp uno float %r, %r\n"
        "  %nan = call float @ag_canon_nan_f32()\n"
        "  %o = select i1 %un, float %nan, float %r\n"
        "  ret float %o\n"
        "}\n\n"
        "define internal float @ag_fmul_f32(float %a, float %b) {\n"
        "entry:\n"
        "  %r = fmul float %a, %b\n"
        "  %un = fcmp uno float %r, %r\n"
        "  %nan = call float @ag_canon_nan_f32()\n"
        "  %o = select i1 %un, float %nan, float %r\n"
        "  ret float %o\n"
        "}\n\n"
        "define internal float @ag_fdiv_f32(float %a, float %b) {\n"
        "entry:\n"
        "  %bz = fcmp oeq float %b, 0.0\n"
        "  br i1 %bz, label %zero, label %normal\n"
        "zero:\n"
        "  %an = fcmp uno float %a, %a\n"
        "  %az = fcmp oeq float %a, 0.0\n"
        "  %isnan0 = or i1 %an, %az\n"
        "  br i1 %isnan0, label %retnan, label %infsign\n"
        "retnan:\n"
        "  %nan0 = call float @ag_canon_nan_f32()\n"
        "  ret float %nan0\n"
        "infsign:\n"
        "  %ab = bitcast float %a to i32\n"
        "  %bb = bitcast float %b to i32\n"
        "  %xb = xor i32 %ab, %bb\n"
        "  %neg = icmp slt i32 %xb, 0\n"
        "  %pinf = bitcast i32 2139095040 to float\n"
        "  %ninf = bitcast i32 -8388608 to float\n"
        "  %res = select i1 %neg, float %ninf, float %pinf\n"
        "  ret float %res\n"
        "normal:\n"
        "  %r = fdiv float %a, %b\n"
        "  %un = fcmp uno float %r, %r\n"
        "  %nan = call float @ag_canon_nan_f32()\n"
        "  %o = select i1 %un, float %nan, float %r\n"
        "  ret float %o\n"
        "}\n\n"
        "define internal double @ag_fadd_f64(double %a, double %b) {\n"
        "entry:\n"
        "  %r = fadd double %a, %b\n"
        "  %un = fcmp uno double %r, %r\n"
        "  %nan = call double @ag_canon_nan_f64()\n"
        "  %o = select i1 %un, double %nan, double %r\n"
        "  ret double %o\n"
        "}\n\n"
        "define internal double @ag_fsub_f64(double %a, double %b) {\n"
        "entry:\n"
        "  %r = fsub double %a, %b\n"
        "  %un = fcmp uno double %r, %r\n"
        "  %nan = call double @ag_canon_nan_f64()\n"
        "  %o = select i1 %un, double %nan, double %r\n"
        "  ret double %o\n"
        "}\n\n"
        "define internal double @ag_fmul_f64(double %a, double %b) {\n"
        "entry:\n"
        "  %r = fmul double %a, %b\n"
        "  %un = fcmp uno double %r, %r\n"
        "  %nan = call double @ag_canon_nan_f64()\n"
        "  %o = select i1 %un, double %nan, double %r\n"
        "  ret double %o\n"
        "}\n\n"
        "define internal double @ag_fdiv_f64(double %a, double %b) {\n"
        "entry:\n"
        "  %bz = fcmp oeq double %b, 0.0\n"
        "  br i1 %bz, label %zero, label %normal\n"
        "zero:\n"
        "  %an = fcmp uno double %a, %a\n"
        "  %az = fcmp oeq double %a, 0.0\n"
        "  %isnan0 = or i1 %an, %az\n"
        "  br i1 %isnan0, label %retnan, label %infsign\n"
        "retnan:\n"
        "  %nan0 = call double @ag_canon_nan_f64()\n"
        "  ret double %nan0\n"
        "infsign:\n"
        "  %ab = bitcast double %a to i64\n"
        "  %bb = bitcast double %b to i64\n"
        "  %xb = xor i64 %ab, %bb\n"
        "  %neg = icmp slt i64 %xb, 0\n"
        "  %pinf = bitcast i64 9218868437227405312 to double\n");
lb_str(b,
        
                "  %ninf = bitcast i64 -4503599627370496 to double\n"
        "  %res = select i1 %neg, double %ninf, double %pinf\n"
        "  ret double %res\n"
        "normal:\n"
        "  %r = fdiv double %a, %b\n"
        "  %un = fcmp uno double %r, %r\n"
        "  %nan = call double @ag_canon_nan_f64()\n"
        "  %o = select i1 %un, double %nan, double %r\n"
        "  ret double %o\n"
        "}\n\n");
    lb_str(b,
        
                "define internal float @ag_f32_from_f64(double %v) {\n"
        "entry:\n"
        "  %r = fptrunc double %v to float\n"
        "  %un = fcmp uno float %r, %r\n"
        "  %nan = call float @ag_canon_nan_f32()\n"
        "  %o = select i1 %un, float %nan, float %r\n"
        "  ret float %o\n"
        "}\n\n"
        "define internal double @ag_f64_from_f32(float %v) {\n"
        "entry:\n"
        "  %r = fpext float %v to double\n"
        "  %un = fcmp uno double %r, %r\n"
        "  %nan = call double @ag_canon_nan_f64()\n"
        "  %o = select i1 %un, double %nan, double %r\n"
        "  ret double %o\n"
        "}\n\n"
        "define internal i32 @ag_f64_to_i32(double %v) {\n"
        "entry:\n"
        "  %nan = fcmp uno double %v, %v\n"
        "  br i1 %nan, label %ret0, label %chklo\n"
        "ret0:\n"
        "  ret i32 0\n"
        "chklo:\n"
        "  %lt = fcmp olt double %v, -2147483648.0\n"
        "  br i1 %lt, label %retmin, label %chkhi\n"
        "retmin:\n"
        "  ret i32 -2147483648\n"
        "chkhi:\n"
        "  %gt = fcmp ogt double %v, 2147483647.0\n"
        "  br i1 %gt, label %retmax, label %conv\n"
        "retmax:\n"
        "  ret i32 2147483647\n"
        "conv:\n"
        "  %r = fptosi double %v to i32\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i32 @ag_f64_to_u32(double %v) {\n"
        "entry:\n"
        "  %nan = fcmp uno double %v, %v\n"
        "  %neg = fcmp olt double %v, 0.0\n"
        "  %zero = or i1 %nan, %neg\n"
        "  br i1 %zero, label %ret0, label %chkhi\n"
        "ret0:\n"
        "  ret i32 0\n"
        "chkhi:\n"
        "  %gt = fcmp ogt double %v, 4294967295.0\n"
        "  br i1 %gt, label %retmax, label %conv\n"
        "retmax:\n"
        "  ret i32 -1\n"
        "conv:\n"
        "  %r = fptoui double %v to i32\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_f64_to_i64(double %v) {\n"
        "entry:\n"
        "  %nan = fcmp uno double %v, %v\n"
        "  br i1 %nan, label %ret0, label %chkhi\n"
        "ret0:\n"
        "  ret i64 0\n"
        "chkhi:\n"
        "  %ge = fcmp oge double %v, 9223372036854775808.0\n"
        "  br i1 %ge, label %retmax, label %chklo\n"
        "retmax:\n"
        "  ret i64 9223372036854775807\n"
        "chklo:\n"
        "  %lt = fcmp olt double %v, -9223372036854775808.0\n"
        "  br i1 %lt, label %retmin, label %conv\n"
        "retmin:\n"
        "  ret i64 -9223372036854775808\n"
        "conv:\n"
        "  %r = fptosi double %v to i64\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i64 @ag_f64_to_u64(double %v) {\n"
        "entry:\n"
        "  %nan = fcmp uno double %v, %v\n"
        "  %le = fcmp ole double %v, 0.0\n"
        "  %zero = or i1 %nan, %le\n"
        "  br i1 %zero, label %ret0, label %chkhi\n"
        "ret0:\n"
        "  ret i64 0\n"
        "chkhi:\n"
        "  %ge = fcmp oge double %v, 18446744073709551616.0\n"
        "  br i1 %ge, label %retmax, label %conv\n"
        "retmax:\n"
        "  ret i64 -1\n"
        "conv:\n"
        "  %r = fptoui double %v to i64\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i32 @ag_f32_to_i32(float %v) {\n"
        "entry:\n"
        "  %d = fpext float %v to double\n"
        "  %r = call i32 @ag_f64_to_i32(double %d)\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i32 @ag_f32_to_u32(float %v) {\n"
        "entry:\n"
        "  %d = fpext float %v to double\n"
        "  %r = call i32 @ag_f64_to_u32(double %d)\n"
        "  ret i32 %r\n"
        "}\n\n"
        "define internal i64 @ag_f32_to_i64(float %v) {\n"
        "entry:\n"
        "  %d = fpext float %v to double\n"
        "  %r = call i64 @ag_f64_to_i64(double %d)\n"
        "  ret i64 %r\n"
        "}\n\n"
        "define internal i64 @ag_f32_to_u64(float %v) {\n"
        "entry:\n"
        "  %d = fpext float %v to double\n");
lb_str(b,
        
                "  %r = call i64 @ag_f64_to_u64(double %d)\n"
        "  ret i64 %r\n"
        "}\n\n");
}

static void emit_fn_symbol(LBuf *b, const BcModule *mod, uint32_t idx) {
    const BcFunction *fn = &mod->funcs[idx];
    if ((fn->flags & BC_FUNC_EXTERN) != 0) {
        lb_bytes(b, fn->name, fn->name_len);
    } else {
        lb_fmt(b, "ag_fn_%u", (unsigned)idx);
    }
}

static bool defined_here(const LlvmCtx *ctx, uint32_t idx) {
    const BcFunction *fn = &ctx->mod->funcs[idx];
    if ((fn->flags & BC_FUNC_EXTERN) != 0) {
        return false;
    }
    if (ctx->emit_defs != NULL) {
        return ctx->emit_defs[idx];
    }
    return true;
}

static void emit_fn_signature(const LlvmCtx *ctx, LBuf *b, uint32_t idx,
                              bool with_param_names) {
    const BcModule *mod = ctx->mod;
    const BcFunction *fn = &mod->funcs[idx];
    char rt[48];
    uint32_t j;
    (void)llvm_value_type(ctx, fn->ret_type, rt, sizeof(rt));
    lb_fmt(b, "%s @", rt);
    emit_fn_symbol(b, mod, idx);
    lb_str(b, "(");
    for (j = 0; j < fn->nparams; j++) {
        char pt[48];
        (void)llvm_param_type(ctx, fn->local_types[j], pt, sizeof(pt));
        if (j > 0) {
            lb_str(b, ", ");
        }
        if (with_param_names) {
            lb_fmt(b, "%s %%ag_l%u", pt, (unsigned)j);
        } else {
            lb_str(b, pt);
        }
    }
    lb_str(b, ")");
}

static bool emit_type_defs(const LlvmCtx *ctx, LBuf *b, const char **err) {
    const BcModule *mod = ctx->mod;
    uint32_t i;
    lb_str(b, "%ag_str = type { ptr, i32 }\n"
              "%ag_slice = type { ptr, i64 }\n"
              "%ag_fn = type { ptr, ptr }\n"
              "%RtTrapFrame = type { ptr, ptr, i32, i32, i32 }\n"
              "%RtException = type { i32, ptr, i32, i64 }\n");
    for (i = AEGIR_BUILTIN_TYPE_COUNT; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        bool rec = ctx->recursive != NULL && ctx->recursive[i];
        if (td->kind != (uint32_t)TY_ARRAY &&
            td->kind != (uint32_t)TY_STRUCT &&
            td->kind != (uint32_t)TY_ENUM) {
            continue;
        }
        lb_fmt(b, "%%%s%u = type ", rec ? "ag_body_" : "ag_ty_", (unsigned)i);
        if (td->kind == (uint32_t)TY_ARRAY) {
            char et[48];
            (void)llvm_value_type(ctx, td->base, et, sizeof(et));
            lb_fmt(b, "{ [%u x %s] }\n", (unsigned)td->array_len, et);
            continue;
        }
        if (td->kind == (uint32_t)TY_STRUCT) {
            uint32_t j;
            lb_str(b, "{ ");
            for (j = 0; j < td->nfields; j++) {
                char ft[48];
                (void)llvm_value_type(ctx, td->field_types[j], ft, sizeof(ft));
                lb_fmt(b, "%s%s", j == 0 ? "" : ", ", ft);
            }
            lb_str(b, " }\n");
            continue;
        }
        if (td->kind == (uint32_t)TY_ENUM) {
            uint32_t uoff = 0;
            uint32_t usize = 0;
            TypeLayout body;
            uint32_t arr;
            if (!enum_union_info(mod, (TypeId)i, &uoff, &usize) ||
                !layout_aggregate_body(mod, (TypeId)i, &body)) {
                *err = "invalid enum layout while emitting LLVM IR";
                return false;
            }
            if (body.align <= 4u) {
                arr = (usize + 3u) / 4u;
                lb_fmt(b, "{ i32, [%u x i32] }\n", (unsigned)arr);
            } else {
                arr = (usize + 7u) / 8u;
                lb_fmt(b, "{ i32, [4 x i8], [%u x i64] }\n", (unsigned)arr);
            }
            continue;
        }
    }
    lb_str(b, "\n");
    return true;
}

static void emit_string_tables(const BcModule *mod, LBuf *b) {
    uint32_t i;
    for (i = 0; i < mod->nstrings; i++) {
        const BcString *s = &mod->strings[i];
        if (s->len == 0) {
            lb_fmt(b,
                   "@ag_strtab_%u = private unnamed_addr constant [1 x i8] "
                   "c\"\\00\", align 1\n",
                   (unsigned)i);
        } else {
            lb_fmt(b,
                   "@ag_strtab_%u = private unnamed_addr constant [%u x i8] "
                   "c\"",
                   (unsigned)i, (unsigned)s->len);
            lb_llvm_bytes(b, s->data, s->len);
            lb_str(b, "\", align 1\n");
        }
    }
    if (mod->nstrings > 0) {
        lb_str(b, "\n");
    }
}

static void emit_globals(const LlvmCtx *ctx, LBuf *b) {
    const BcModule *mod = ctx->mod;
    uint32_t i;
    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeKind gk = (TypeKind)mod->types[g->type].kind;
        char ty[48];
        TypeLayout tl;
        (void)llvm_value_type(ctx, g->type, ty, sizeof(ty));
        if (!layout_type(mod, g->type, &tl)) {
            tl.size = 8;
            tl.align = 8;
        }
        if (ctx->split && !ctx->define_globals) {
            lb_fmt(b, "@ag_g_%u = external%s global %s, align %u\n",
                   (unsigned)i,
                   (g->flags & BC_GLOBAL_TLS) != 0 ? " thread_local" : "", ty,
                   (unsigned)tl.align);
            continue;
        }
        lb_fmt(b, "@ag_g_%u = %s%sglobal %s ", (unsigned)i,
               ctx->split ? "" : "internal ",
               (g->flags & BC_GLOBAL_TLS) != 0 ? "thread_local " : "", ty);
        if ((g->flags & BC_GLOBAL_STATIC) != 0 && gk == TY_BOOL) {
            lb_fmt(b, "%s", g->init_bits != 0 ? "1" : "0");
        } else if ((g->flags & BC_GLOBAL_STATIC) != 0 && gk == TY_I32) {
            lb_fmt(b, "%d", (int32_t)(uint32_t)g->init_bits);
        } else if ((g->flags & BC_GLOBAL_STATIC) != 0 && gk == TY_U32) {
            lb_fmt(b, "%d", (int32_t)(uint32_t)g->init_bits);
        } else if ((g->flags & BC_GLOBAL_STATIC) != 0 && gk == TY_I64) {
            lb_fmt(b, "%" PRId64, (int64_t)g->init_bits);
        } else if ((g->flags & BC_GLOBAL_STATIC) != 0 && gk == TY_U64) {
            lb_fmt(b, "%" PRId64, (int64_t)g->init_bits);
        } else {
            lb_str(b, "zeroinitializer");
        }
        lb_fmt(b, ", align %u\n", (unsigned)tl.align);
    }
    if (mod->nglobals > 0) {
        lb_str(b, "\n");
    }
    lb_str(b, "@ag_nl = private unnamed_addr constant [1 x i8] c\"\\0a\", align 1\n");
}

static void emit_source_constants(const LlvmCtx *ctx, LBuf *b) {
    const BcModule *mod = ctx->mod;
    const char *src = ctx->source_path != NULL ? ctx->source_path : "<unknown>";
    uint32_t i;
    if (!ctx->track_frames) {
        return;
    }
    lb_str(b, "@ag_srcpath = private unnamed_addr constant [");
    lb_fmt(b, "%zu x i8] c\"", strlen(src) + 1u);
    lb_cstr_escaped(b, src);
    lb_str(b, "\", align 1\n");
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        if (!defined_here(ctx, i)) {
            continue;
        }
        lb_fmt(b, "@ag_fnname_%u = private unnamed_addr constant [%u x i8] c\"",
               (unsigned)i, (unsigned)(fn->name_len + 1u));
        lb_llvm_bytes(b, fn->name, fn->name_len);
        lb_str(b, "\\00\", align 1\n");
    }
    lb_str(b, "\n");
}

static bool spawn_target_used(const BcModule *mod, uint32_t target) {
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            if ((BcOp)fn->code[pc].op == BC_SPAWN &&
                fn->code[pc].operand == target) {
                return true;
            }
        }
    }
    return false;
}

static bool emit_spawn_support(LlvmCtx *ctx, LBuf *b, const char **err) {
    const BcModule *mod = ctx->mod;
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if (!spawn_target_used(mod, i)) {
            continue;
        }
        lb_fmt(b, "%%ag_spawn_args_%u = type { ", (unsigned)i);
        if (fn->nparams == 0) {
            lb_str(b, "i8");
        } else {
            for (j = 0; j < fn->nparams; j++) {
                char pt[48];
                (void)llvm_param_type(ctx, fn->local_types[j], pt, sizeof(pt));
                lb_fmt(b, "%s%s", j == 0 ? "" : ", ", pt);
            }
        }
        lb_str(b, " }\n");
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        uint32_t size = 1;
        uint32_t align = 1;
        uint32_t *vals = NULL;
        uint32_t off = 0;
        bool def_here;
        if (!spawn_target_used(mod, i)) {
            continue;
        }
        if (fn->nparams > 0) {
            vals = (uint32_t *)malloc(fn->nparams * sizeof(uint32_t));
            if (vals == NULL) {
                *err = "out of memory emitting spawn trampoline";
                return false;
            }
            if (!struct_layout_of_types(mod, fn->local_types, fn->nparams,
                                        &size, &align)) {
                free(vals);
                *err = "invalid spawn argument layout";
                return false;
            }
        }
        (void)align;
        (void)size;
        def_here = !ctx->split || defined_here(ctx, i);
        if (!def_here) {
            lb_fmt(b, "declare void @ag_spawn_trampoline_%u(ptr)\n",
                   (unsigned)i);
            free(vals);
            continue;
        }
        lb_fmt(b, "define %svoid @ag_spawn_trampoline_%u(ptr %%arg) {\n",
               ctx->split ? "" : "internal ", (unsigned)i);
        lb_str(b, "entry:\n");
        for (j = 0; j < fn->nparams; j++) {
            TypeLayout fl;
            uint64_t off64 = off;
            char pt[48];
            uint32_t gid;
            if (is_ref_kind(mod, fn->local_types[j])) {
                fl.size = AEGIR_LAYOUT_PTR_SIZE;
                fl.align = AEGIR_LAYOUT_PTR_SIZE;
            } else if (!layout_type(mod, fn->local_types[j], &fl)) {
                free(vals);
                *err = "invalid spawn parameter layout";
                return false;
            }
            off64 = (off64 + fl.align - 1u) / fl.align * fl.align;
            (void)llvm_param_type(ctx, fn->local_types[j], pt, sizeof(pt));
            gid = ctx->next_tmp++;
            lb_fmt(b, "  %%t%u = getelementptr i8, ptr %%arg, i64 %llu\n",
                   (unsigned)gid, (unsigned long long)off64);
            vals[j] = ctx->next_tmp++;
            lb_fmt(b, "  %%t%u = load %s, ptr %%t%u, align 1\n",
                   (unsigned)vals[j], pt, (unsigned)gid);
            off = (uint32_t)(off64 + fl.size);
        }
        {
            char rt[48];
            (void)llvm_value_type(ctx, fn->ret_type, rt, sizeof(rt));
            if (fn->ret_type == TID_VOID) {
                lb_str(b, "  call void @");
            } else {
                uint32_t rid = ctx->next_tmp++;
                lb_fmt(b, "  %%t%u = call %s @", (unsigned)rid, rt);
            }
            emit_fn_symbol(b, mod, i);
            lb_str(b, "(");
            for (j = 0; j < fn->nparams; j++) {
                char pty[48];
                (void)llvm_param_type(ctx, fn->local_types[j], pty,
                                      sizeof(pty));
                lb_fmt(b, "%s%s %%t%u", j == 0 ? "" : ", ", pty,
                       (unsigned)vals[j]);
            }
            lb_str(b, ")\n");
        }
        lb_str(b, "  call void @rt_free(ptr %arg)\n");
        lb_str(b, "  ret void\n}\n\n");
        free(vals);
    }
    return true;
}

static bool collect_closure_info(LlvmCtx *ctx, const char **err) {
    const BcModule *mod = ctx->mod;
    uint32_t fi;
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            const BcInstr *ins = &fn->code[pc];
            uint32_t target;
            uint32_t ncap;
            TypeId ft;
            LlvmClosureInfo *info;
            const BcTypeDef *ftd;
            const BcFunction *callee;
            if ((BcOp)ins->op != BC_MAKE_CLOSURE) {
                continue;
            }
            target = ins->operand;
            ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
            ft = BC_CLOSURE_IMM_TYPE(ins->imm);
            if (target >= mod->nfuncs || (size_t)ft >= (size_t)mod->ntypes) {
                *err = "invalid closure target in LLVM backend";
                return false;
            }
            info = &ctx->closures[target];
            if (info->used &&
                (info->ncap != ncap || info->ftype != ft)) {
                *err = "conflicting closure target in LLVM backend";
                return false;
            }
            if (!info->used) {
                ftd = &mod->types[ft];
                callee = &mod->funcs[target];
                info->used = true;
                info->ncap = ncap;
                info->ftype = ft;
                info->nexp = ftd->nfields;
                if (info->nexp + ncap > callee->nparams ||
                    (callee->nparams > 0 && callee->local_types == NULL)) {
                    *err = "invalid closure signature in LLVM backend";
                    return false;
                }
                if (ncap > 0) {
                    info->env_offsets =
                        (uint32_t *)calloc(ncap, sizeof(uint32_t));
                    if (info->env_offsets == NULL) {
                        *err = "out of memory collecting closure environment";
                        return false;
                    }
                    if (!field_offsets_of_types(
                            mod, &callee->local_types[info->nexp], ncap,
                            info->env_offsets, &info->env_size,
                            &info->env_align)) {
                        *err = "invalid closure capture layout";
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

static void free_closure_info(LlvmCtx *ctx) {
    uint32_t i;
    if (ctx->closures == NULL) {
        return;
    }
    for (i = 0; i < ctx->mod->nfuncs; i++) {
        free(ctx->closures[i].env_offsets);
    }
    free(ctx->closures);
    ctx->closures = NULL;
}

static bool emit_closure_support(LlvmCtx *ctx, LBuf *b, const char **err) {
    const BcModule *mod = ctx->mod;
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const LlvmClosureInfo *info = &ctx->closures[i];
        const BcFunction *target;
        const BcTypeDef *ftd;
        uint32_t nexp;
        uint32_t ncap;
        uint32_t j;
        char (*argvals)[32];
        char (*capvals)[32];
        char rt[48];
        if (!info->used) {
            continue;
        }
        target = &mod->funcs[i];
        ftd = &mod->types[info->ftype];
        nexp = info->nexp;
        ncap = info->ncap;
        argvals = (char (*)[32])calloc(nexp == 0 ? 1u : nexp, sizeof(*argvals));
        capvals = (char (*)[32])calloc(ncap == 0 ? 1u : ncap, sizeof(*capvals));
        if (argvals == NULL || capvals == NULL) {
            free(argvals);
            free(capvals);
            *err = "out of memory emitting closure invoker";
            return false;
        }
        lb_fmt(b,
               "define internal void @ag_invoke_%u(ptr %%envp, ptr %%args, "
               "ptr %%ret) {\nentry:\n",
               (unsigned)i);
        for (j = 0; j < nexp; j++) {
            TypeId pt = ftd->field_types[j];
            char ty[48];
            (void)llvm_value_type(ctx, pt, ty, sizeof(ty));
            lb_fmt(b,
                   "  %%av%u_p = getelementptr i8, ptr %%args, i64 %llu\n",
                   (unsigned)j, (unsigned long long)j * 8u);
            lb_fmt(b,
                   "  %%av%u_pp = load ptr, ptr %%av%u_p, align 1\n",
                   (unsigned)j, (unsigned)j);
            lb_fmt(b, "  %%av%u = load %s, ptr %%av%u_pp, align 1\n",
                   (unsigned)j, ty, (unsigned)j);
            (void)snprintf(argvals[j], 32, "%%av%u", (unsigned)j);
        }
        for (j = 0; j < ncap; j++) {
            TypeId ct = target->local_types[nexp + j];
            char ty[48];
            (void)llvm_value_type(ctx, ct, ty, sizeof(ty));
            lb_fmt(b,
                   "  %%cv%u_p = getelementptr i8, ptr %%envp, i64 %u\n",
                   (unsigned)j, (unsigned)info->env_offsets[j]);
            lb_fmt(b, "  %%cv%u = load %s, ptr %%cv%u_p, align 1\n",
                   (unsigned)j, ty, (unsigned)j);
            (void)snprintf(capvals[j], 32, "%%cv%u", (unsigned)j);
        }
        (void)llvm_value_type(ctx, target->ret_type, rt, sizeof(rt));
        if (target->ret_type == TID_VOID) {
            lb_str(b, "  call void @");
        } else {
            lb_fmt(b, "  %%ag_res = call %s @", rt);
        }
        emit_fn_symbol(b, mod, i);
        lb_str(b, "(");
        for (j = 0; j < target->nparams; j++) {
            TypeId pt = target->local_types[j];
            char pty[48];
            const char *val = j < nexp ? argvals[j] : capvals[j - nexp];
            (void)llvm_param_type(ctx, pt, pty, sizeof(pty));
            lb_fmt(b, "%s%s %s", j == 0 ? "" : ", ", pty, val);
        }
        lb_str(b, ")\n");
        if (target->ret_type != TID_VOID) {
            lb_fmt(b, "  store %s %%ag_res, ptr %%ret, align 1\n", rt);
        }
        lb_str(b, "  ret void\n}\n\n");
        free(argvals);
        free(capvals);
    }
    return true;
}

static bool emit_wrapper_call_body(LlvmCtx *ctx, LBuf *b, uint32_t fn_index,
                                   const TypeId *param_types,
                                   uint32_t nparams, TypeId ret_type,
                                   const char **err) {
    const BcModule *mod = ctx->mod;
    LlvmAbiInfo ret_info;
    char ret_abi_ty[64];
    char ret_int_ty[64];
    char (*vals)[32];
    uint32_t tmp = 0;
    uint32_t j;
    vals = (char (*)[32])calloc(nparams == 0 ? 1u : nparams, sizeof(*vals));
    if (vals == NULL) {
        *err = "out of memory emitting C ABI wrapper";
        return false;
    }
    if (!abi_c_return_type(ctx, ret_type, &ret_info, ret_abi_ty,
                           sizeof(ret_abi_ty))) {
        free(vals);
        *err = "invalid C ABI return type";
        return false;
    }
    (void)llvm_value_type(ctx, ret_type, ret_int_ty, sizeof(ret_int_ty));
    if (ret_type != TID_VOID && ret_info.kind == LLVM_ABI_SMALL) {
        lb_str(b, "  %ag_abir = alloca [16 x i8], align 16\n");
    }
    for (j = 0; j < nparams; j++) {
        LlvmAbiInfo pi;
        if (!llvm_abi_info(mod, param_types[j], &pi)) {
            free(vals);
            *err = "invalid C ABI parameter type";
            return false;
        }
        if (pi.kind == LLVM_ABI_DIRECT) {
            (void)snprintf(vals[j], 32, "%%ag_a%u", (unsigned)j);
        } else if (pi.kind == LLVM_ABI_SMALL) {
            char bufname[32];
            char anames[2][32];
            const char *av[2];
            char ity[48];
            uint32_t lid;
            uint32_t k;
            (void)snprintf(bufname, sizeof(bufname), "%%ag_abip_%u",
                           (unsigned)j);
            for (k = 0; k < pi.neight; k++) {
                (void)snprintf(anames[k], sizeof(anames[k]),
                               "%%ag_a%u_%u", (unsigned)j, (unsigned)k);
            }
            av[0] = anames[0];
            av[1] = pi.neight > 1u ? anames[1] : anames[0];
            lb_fmt(b, "  %s = alloca [16 x i8], align 16\n", bufname);
            emit_abi_store_small_values(&pi, b, &tmp, bufname, av);
            (void)llvm_param_type(ctx, param_types[j], ity, sizeof(ity));
            lid = tmp++;
            lb_fmt(b, "  %%t%u = load %s, ptr %s, align 1\n",
                   (unsigned)lid, ity, bufname);
            (void)snprintf(vals[j], 32, "%%t%u", (unsigned)lid);
        } else {
            char ity[48];
            uint32_t lid;
            (void)llvm_param_type(ctx, param_types[j], ity, sizeof(ity));
            lid = tmp++;
            lb_fmt(b, "  %%t%u = load %s, ptr %%ag_a%u, align 1\n",
                   (unsigned)lid, ity, (unsigned)j);
            (void)snprintf(vals[j], 32, "%%t%u", (unsigned)lid);
        }
    }
    if (ret_type == TID_VOID) {
        lb_str(b, "  call void @");
    } else {
        lb_fmt(b, "  %%ag_res = call %s @", ret_int_ty);
    }
    emit_fn_symbol(b, mod, fn_index);
    lb_str(b, "(");
    for (j = 0; j < nparams; j++) {
        char pty[48];
        (void)llvm_param_type(ctx, param_types[j], pty, sizeof(pty));
        lb_fmt(b, "%s%s %s", j == 0 ? "" : ", ", pty, vals[j]);
    }
    lb_str(b, ")\n");
    if (ret_type == TID_VOID) {
        lb_str(b, "  ret void\n");
    } else if (ret_info.kind == LLVM_ABI_DIRECT) {
        lb_fmt(b, "  ret %s %%ag_res\n", ret_abi_ty);
    } else if (ret_info.kind == LLVM_ABI_SMALL) {
        char vals2[2][32];
        char retval[32];
        lb_fmt(b, "  store %s %%ag_res, ptr %%ag_abir, align 1\n", ret_int_ty);
        emit_abi_extract_small(&ret_info, b, &tmp, "%ag_abir", vals2);
        emit_abi_build_small_return(&ret_info, b, &tmp, vals2, retval,
                                    sizeof(retval));
        lb_fmt(b, "  ret %s %s\n", ret_abi_ty, retval);
    } else {
        lb_fmt(b, "  store %s %%ag_res, ptr %%ag_sret, align 1\n",
               ret_int_ty);
        lb_str(b, "  ret void\n");
    }
    free(vals);
    return true;
}

static bool emit_trampoline_extern_body(LlvmCtx *ctx, LBuf *b,
                                        const BcFunction *target,
                                        const char **err) {
    LlvmAbiInfo ret_info;
    char ret_abi_ty[64];
    LlvmArg *args = NULL;
    uint32_t an = 0;
    uint32_t ac = 0;
    uint32_t j;
    if (!abi_c_return_type(ctx, target->ret_type, &ret_info, ret_abi_ty,
                           sizeof(ret_abi_ty))) {
        *err = "invalid C ABI return type";
        return false;
    }
    if (target->ret_type != TID_VOID && ret_info.kind == LLVM_ABI_MEMORY) {
        char agg[48];
        char attr[80];
        abi_aggregate_llvm_type(ctx, target->ret_type, agg, sizeof(agg));
        (void)snprintf(attr, sizeof(attr), "sret(%s) align %u", agg,
                       (unsigned)ret_info.layout.align);
        if (!llvm_arg_push(&args, &an, &ac, "ptr", attr,
                           "%ag_sret")) {
            *err = "out of memory emitting callback trampoline";
            return false;
        }
    }
    for (j = 0; j < target->nparams; j++) {
        LlvmAbiInfo pi;
        TypeId pt = target->local_types[j];
        if (!llvm_abi_info(ctx->mod, pt, &pi)) {
            free(args);
            *err = "invalid C ABI parameter type";
            return false;
        }
        if (pi.kind == LLVM_ABI_DIRECT) {
            char pty[48];
            char name[32];
            (void)llvm_param_type(ctx, pt, pty, sizeof(pty));
            (void)snprintf(name, sizeof(name), "%%ag_a%u", (unsigned)j);
            if (!llvm_arg_push(&args, &an, &ac, pty, "", name)) {
                free(args);
                *err = "out of memory emitting callback trampoline";
                return false;
            }
        } else if (pi.kind == LLVM_ABI_SMALL) {
            uint32_t k;
            char st[16];
            char name[32];
            for (k = 0; k < pi.neight; k++) {
                abi_scalar_type_text(pi.cls[k], st, sizeof(st));
                (void)snprintf(name, sizeof(name), "%%ag_a%u_%u",
                               (unsigned)j, (unsigned)k);
                if (!llvm_arg_push(&args, &an, &ac, st, "", name)) {
                    free(args);
                    *err = "out of memory emitting callback trampoline";
                    return false;
                }
            }
        } else {
            char agg[48];
            char attr[80];
            char name[32];
            abi_aggregate_llvm_type(ctx, pt, agg, sizeof(agg));
            (void)snprintf(attr, sizeof(attr), "byval(%s) align %u", agg,
                           (unsigned)pi.layout.align);
            (void)snprintf(name, sizeof(name), "%%ag_a%u", (unsigned)j);
            if (!llvm_arg_push(&args, &an, &ac, "ptr", attr, name)) {
                free(args);
                *err = "out of memory emitting callback trampoline";
                return false;
            }
        }
    }
    if (target->ret_type == TID_VOID ||
        ret_info.kind == LLVM_ABI_MEMORY) {
        lb_str(b, "  call void @");
    } else {
        lb_fmt(b, "  %%ag_res = call %s @", ret_abi_ty);
    }
    lb_bytes(b, target->name, target->name_len);
    lb_str(b, "(");
    emit_llvm_arg_list(b, args, an);
    lb_str(b, ")\n");
    free(args);
    if (target->ret_type == TID_VOID ||
        ret_info.kind == LLVM_ABI_MEMORY) {
        lb_str(b, "  ret void\n");
    } else {
        lb_fmt(b, "  ret %s %%ag_res\n", ret_abi_ty);
    }
    return true;
}

static bool emit_cb_trampolines(LlvmCtx *ctx, LBuf *b, const char **err) {
    const BcModule *mod = ctx->mod;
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
        LlvmAbiInfo ret_info;
        char ret_abi_ty[64];
        if (used[i] == 0u) {
            continue;
        }
        target = &mod->funcs[i];
        if (!abi_c_return_type(ctx, target->ret_type, &ret_info, ret_abi_ty,
                               sizeof(ret_abi_ty))) {
            free(used);
            *err = "invalid C ABI return type in callback trampoline";
            return false;
        }
        lb_fmt(b, "define internal %s @ag_cb_trampoline_%u(", ret_abi_ty,
               (unsigned)i);
        if (!emit_c_abi_param_list(ctx, b, target->local_types,
                                   target->nparams, target->ret_type, "ag_a",
                                   true, err)) {
            free(used);
            return false;
        }
        lb_str(b, ") {\nentry:\n");
        if ((target->flags & BC_FUNC_EXTERN) != 0) {
            if (!emit_trampoline_extern_body(ctx, b, target, err)) {
                free(used);
                return false;
            }
        } else if (!emit_wrapper_call_body(ctx, b, i, target->local_types,
                                           target->nparams, target->ret_type,
                                           err)) {
            free(used);
            return false;
        }
        lb_str(b, "}\n\n");
    }
    free(used);
    return true;
}

static bool emit_export_wrappers(LlvmCtx *ctx, LBuf *b, const char **err) {
    const BcModule *mod = ctx->mod;
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        LlvmAbiInfo ret_info;
        char ret_abi_ty[64];
        if ((fn->flags & BC_FUNC_EXPORT) == 0) {
            continue;
        }
        if (!abi_c_return_type(ctx, fn->ret_type, &ret_info, ret_abi_ty,
                               sizeof(ret_abi_ty))) {
            *err = "invalid C ABI return type in export wrapper";
            return false;
        }
        lb_fmt(b, "define %s @", ret_abi_ty);
        lb_bytes(b, fn->name, fn->name_len);
        lb_str(b, "(");
        if (!emit_c_abi_param_list(ctx, b, fn->local_types, fn->nparams,
                                   fn->ret_type, "ag_a", true, err)) {
            return false;
        }
        lb_str(b, ") {\nentry:\n");
        if (!emit_wrapper_call_body(ctx, b, i, fn->local_types, fn->nparams,
                                    fn->ret_type, err)) {
            return false;
        }
        lb_str(b, "}\n\n");
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Function body emission helpers                                      */
/* ------------------------------------------------------------------ */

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
    if (op_is_flagged_arith(op) && (ins->operand & BC_OPF_NOCHECK) != 0) {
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
    case BC_THROW: case BC_MAKE_CLOSURE: case BC_CALL_FN:
        return true;
    default:
        return false;
    }
}

static void zero_literal(const char *ty, char *out, size_t cap) {
    if (strcmp(ty, "ptr") == 0) {
        (void)snprintf(out, cap, "null");
    } else {
        (void)snprintf(out, cap, "zeroinitializer");
    }
}

static void slot_ptr(LlvmCtx *ctx, uint32_t slot, char *out, size_t cap) {
    uint32_t id = ctx->next_tmp++;
    lb_fmt(ctx->body, "  %%t%u = getelementptr i8, ptr %%ag_s, i64 %llu\n",
           (unsigned)id,
           (unsigned long long)((uint64_t)slot * (uint64_t)ctx->slot_size));
    (void)snprintf(out, cap, "%%t%u", (unsigned)id);
}

static void load_at(LlvmCtx *ctx, const char *ptr, const char *ty, char *out,
                    size_t cap) {
    uint32_t id = ctx->next_tmp++;
    lb_fmt(ctx->body, "  %%t%u = load %s, ptr %s, align 1\n", (unsigned)id,
           ty, ptr);
    (void)snprintf(out, cap, "%%t%u", (unsigned)id);
}

static void store_at(LlvmCtx *ctx, const char *ptr, const char *ty,
                     const char *val) {
    lb_fmt(ctx->body, "  store %s %s, ptr %s, align 1\n", ty, val, ptr);
}

static void slot_load(LlvmCtx *ctx, uint32_t slot, TypeId ty, char *out,
                      size_t cap) {
    char p[32];
    char tn[48];
    slot_ptr(ctx, slot, p, sizeof(p));
    (void)llvm_value_type(ctx, ty, tn, sizeof(tn));
    load_at(ctx, p, tn, out, cap);
}

static void slot_store(LlvmCtx *ctx, uint32_t slot, TypeId ty,
                       const char *val) {
    char p[32];
    char tn[48];
    slot_ptr(ctx, slot, p, sizeof(p));
    (void)llvm_value_type(ctx, ty, tn, sizeof(tn));
    store_at(ctx, p, tn, val);
}

static void local_ptr_name(uint32_t slot, char *out, size_t cap) {
    (void)snprintf(out, cap, "%%ag_v%u", (unsigned)slot);
}

static void emit_gep_offset(LlvmCtx *ctx, const char *base, uint64_t off,
                            char *out, size_t cap) {
    uint32_t id = ctx->next_tmp++;
    lb_fmt(ctx->body, "  %%t%u = getelementptr i8, ptr %s, i64 %llu\n",
           (unsigned)id, base, (unsigned long long)off);
    (void)snprintf(out, cap, "%%t%u", (unsigned)id);
}

static bool emit_type_size(const LlvmCtx *ctx, TypeId tid, uint32_t *out) {
    TypeLayout tl;
    if (!layout_type(ctx->mod, tid, &tl) || tl.size > UINT32_MAX) {
        return false;
    }
    *out = tl.size;
    return true;
}

static unsigned atomic_width(TypeId t) {
    if (t == TID_BOOL) return 8u;
    if (t == TID_I32 || t == TID_U32) return 32u;
    if (t == TID_I64 || t == TID_U64) return 64u;
    return 0u;
}

static void slot_load_raw(LlvmCtx *ctx, uint32_t slot, const char *ty,
                          char *out, size_t cap) {
    char p[32];
    slot_ptr(ctx, slot, p, sizeof(p));
    load_at(ctx, p, ty, out, cap);
}

static void slot_store_raw(LlvmCtx *ctx, uint32_t slot, const char *ty,
                           const char *val) {
    char p[32];
    slot_ptr(ctx, slot, p, sizeof(p));
    store_at(ctx, p, ty, val);
}

static void scalar_bits_load(LlvmCtx *ctx, uint32_t slot, TypeId tid,
                             char *out, size_t cap) {
    TypeKind k = (TypeKind)ctx->mod->types[tid].kind;
    char v[32];
    if (k == TY_BOOL) {
        uint32_t id;
        slot_load(ctx, slot, tid, v, sizeof(v));
        id = ctx->next_tmp++;
        lb_fmt(ctx->body, "  %%t%u = zext i8 %s to i64\n", (unsigned)id, v);
        (void)snprintf(out, cap, "%%t%u", (unsigned)id);
    } else if (k == TY_I32 || k == TY_U32) {
        uint32_t id;
        slot_load(ctx, slot, tid, v, sizeof(v));
        id = ctx->next_tmp++;
        lb_fmt(ctx->body, "  %%t%u = zext i32 %s to i64\n", (unsigned)id, v);
        (void)snprintf(out, cap, "%%t%u", (unsigned)id);
    } else {
        slot_load(ctx, slot, tid, out, cap);
    }
}

static void scalar_bits_store(LlvmCtx *ctx, uint32_t slot, TypeId tid,
                              const char *bits) {
    TypeKind k = (TypeKind)ctx->mod->types[tid].kind;
    if (k == TY_BOOL) {
        uint32_t cid = ctx->next_tmp++;
        uint32_t zid = ctx->next_tmp++;
        char v[32];
        lb_fmt(ctx->body, "  %%t%u = icmp ne i64 %s, 0\n", (unsigned)cid,
               bits);
        lb_fmt(ctx->body, "  %%t%u = zext i1 %%t%u to i8\n", (unsigned)zid,
               (unsigned)cid);
        (void)snprintf(v, sizeof(v), "%%t%u", (unsigned)zid);
        slot_store(ctx, slot, TID_BOOL, v);
    } else if (k == TY_I32 || k == TY_U32) {
        uint32_t id = ctx->next_tmp++;
        char v[32];
        lb_fmt(ctx->body, "  %%t%u = trunc i64 %s to i32\n", (unsigned)id,
               bits);
        (void)snprintf(v, sizeof(v), "%%t%u", (unsigned)id);
        slot_store(ctx, slot, tid, v);
    } else {
        slot_store(ctx, slot, tid, bits);
    }
}

static void extract_str(LlvmCtx *ctx, const char *val, char *pout,
                        size_t pcap, char *lout, size_t lcap) {
    uint32_t pid = ctx->next_tmp++;
    uint32_t lid = ctx->next_tmp++;
    lb_fmt(ctx->body, "  %%t%u = extractvalue %%ag_str %s, 0\n",
           (unsigned)pid, val);
    lb_fmt(ctx->body, "  %%t%u = extractvalue %%ag_str %s, 1\n",
           (unsigned)lid, val);
    (void)snprintf(pout, pcap, "%%t%u", (unsigned)pid);
    (void)snprintf(lout, lcap, "%%t%u", (unsigned)lid);
}

static void extract_slice(LlvmCtx *ctx, const char *val, char *pout,
                          size_t pcap, char *lout, size_t lcap) {
    uint32_t pid = ctx->next_tmp++;
    uint32_t lid = ctx->next_tmp++;
    lb_fmt(ctx->body, "  %%t%u = extractvalue %%ag_slice %s, 0\n",
           (unsigned)pid, val);
    lb_fmt(ctx->body, "  %%t%u = extractvalue %%ag_slice %s, 1\n",
           (unsigned)lid, val);
    (void)snprintf(pout, pcap, "%%t%u", (unsigned)pid);
    (void)snprintf(lout, lcap, "%%t%u", (unsigned)lid);
}

static void make_str(LlvmCtx *ctx, const char *p, const char *len,
                     char *out, size_t cap) {
    uint32_t a = ctx->next_tmp++;
    uint32_t b = ctx->next_tmp++;
    lb_fmt(ctx->body,
           "  %%t%u = insertvalue %%ag_str zeroinitializer, ptr %s, 0\n",
           (unsigned)a, p);
    lb_fmt(ctx->body,
           "  %%t%u = insertvalue %%ag_str %%t%u, i32 %s, 1\n",
           (unsigned)b, (unsigned)a, len);
    (void)snprintf(out, cap, "%%t%u", (unsigned)b);
}

/* Remove internal debug markers from a function body and attach !dbg
 * metadata to every instruction in source order. */
static bool process_dbg_body(const char *p, size_t len, LBuf *out) {
    size_t pos = 0;
    uint32_t cur = 0;
    while (pos < len) {
        size_t start = pos;
        size_t end;
        while (pos < len && p[pos] != '\n') {
            pos++;
        }
        end = pos;
        if (pos < len && p[pos] == '\n') {
            pos++;
        }
        if (end - start >= 7u && strncmp(p + start, ";@dbg ", 6u) == 0) {
            char tmp[32];
            size_t n = end - (start + 6u);
            if (n >= sizeof(tmp)) {
                n = sizeof(tmp) - 1u;
            }
            memcpy(tmp, p + start + 6u, n);
            tmp[n] = '\0';
            cur = (uint32_t)strtoul(tmp, NULL, 10);
            continue;
        }
        if (cur != 0 && end - start >= 2u && p[start] == ' ' &&
            p[start + 1u] == ' ') {
            lb_bytes(out, p + start, end - start);
            lb_fmt(out, ", !dbg !%u", (unsigned)cur);
            if (pos > end) {
                lb_str(out, "\n");
            }
        } else {
            lb_bytes(out, p + start, end - start);
            if (pos > end) {
                lb_str(out, "\n");
            }
        }
    }
    return !out->failed;
}

/* Returns true when the instruction opcode has a known lowering. */
static bool emit_function_body(LlvmCtx *ctx, uint32_t fi, LBuf *out_body,
                               const char **err) {
    const BcModule *mod = ctx->mod;
    const BcFunction *fn = &mod->funcs[fi];
    FnAnalysis an;
    LBuf body;
    uint32_t pc;
    bool closed = true;
    char scratch[48];

    lb_init(&body);
    if (!analyze_function(mod, fn, &an, err)) {
        lb_free(&body);
        return false;
    }
    ctx->body = &body;
    ctx->max_depth = an.max_depth == 0 ? 1u : an.max_depth;
    ctx->next_tmp = 0;

    {
        uint32_t max_call_args = 0;
        uint32_t max_call_ret = 0;
        for (pc = 0; pc < fn->code_len; pc++) {
            const BcInstr *ci = &fn->code[pc];
            if ((BcOp)ci->op == BC_CALL_FN &&
                (size_t)ci->operand < (size_t)mod->ntypes &&
                mod->types[ci->operand].kind == (uint32_t)TY_FN) {
                const BcTypeDef *ftd = &mod->types[ci->operand];
                uint32_t sz = 0;
                if (ftd->nfields > max_call_args) {
                    max_call_args = ftd->nfields;
                }
                if (ftd->base != TID_VOID) {
                    if (!emit_type_size(ctx, ftd->base, &sz)) {
                        sz = ctx->slot_size;
                    }
                    if (sz > max_call_ret) {
                        max_call_ret = sz;
                    }
                }
            }
        }
        /* Prologue allocas are emitted into out_body first. */
        {
            uint32_t j;
            uint64_t total =
                (uint64_t)ctx->max_depth * (uint64_t)ctx->slot_size;
            char dsuf[32];
            if (ctx->dbg_buf != NULL) {
                uint32_t ploc = ctx->next_mdid++;
                lb_fmt(ctx->dbg_buf,
                       "!%u = !DILocation(line: %u, column: 1, scope: !%u)\n",
                       (unsigned)ploc, (unsigned)ctx->cur_sub_line,
                       (unsigned)ctx->cur_sub_mdid);
                (void)snprintf(dsuf, sizeof(dsuf), ", !dbg !%u",
                               (unsigned)ploc);
            } else {
                dsuf[0] = '\0';
            }
            lb_str(out_body, "entry:\n");
            lb_fmt(out_body,
                   "  %%ag_s = alloca [%u x [%u x i8]], align 8%s\n",
                   (unsigned)ctx->max_depth, (unsigned)ctx->slot_size, dsuf);
            lb_fmt(out_body,
                   "  call void @llvm.memset.p0.i64(ptr %%ag_s, i8 0, i64 "
                   "%llu, i1 false)%s\n",
                   (unsigned long long)total, dsuf);
            if (max_call_args > 0) {
                lb_fmt(out_body,
                       "  %%ag_args = alloca [%u x ptr], align 8%s\n",
                       (unsigned)max_call_args, dsuf);
            }
            if (max_call_ret > 0) {
                lb_fmt(out_body,
                       "  %%ag_ret = alloca [%u x i8], align 16%s\n",
                       (unsigned)max_call_ret, dsuf);
            }
            for (j = 0; j < fn->local_count; j++) {
                TypeId lt = fn->local_types[j];
                char ty[48];
                TypeLayout tl;
                (void)llvm_value_type(ctx, lt, ty, sizeof(ty));
                if (!layout_type(mod, lt, &tl)) {
                    tl.size = 8;
                    tl.align = 8;
                }
                lb_fmt(out_body, "  %%ag_v%u = alloca %s, align %u%s\n",
                       (unsigned)j, ty, (unsigned)tl.align, dsuf);
                if (j >= fn->nparams) {
                    char zl[32];
                    zero_literal(ty, zl, sizeof(zl));
                    lb_fmt(out_body,
                           "  store %s %s, ptr %%ag_v%u, align 1%s\n", ty,
                           zl, (unsigned)j, dsuf);
                } else {
                    char pt[48];
                    (void)llvm_param_type(ctx, lt, pt, sizeof(pt));
                    lb_fmt(out_body,
                           "  store %s %%ag_l%u, ptr %%ag_v%u, align 1%s\n",
                           pt, (unsigned)j, (unsigned)j, dsuf);
                }
            }
            lb_fmt(out_body, "  %%sp = alloca ptr, align 8%s\n", dsuf);
            lb_fmt(out_body, "  %%si32 = alloca i32, align 4%s\n", dsuf);
            lb_fmt(out_body, "  %%si64 = alloca i64, align 8%s\n", dsuf);
            if (ctx->track_frames) {
                lb_fmt(out_body,
                       "  call void @ag_frame_enter(ptr @ag_fnname_%u, i32 %u, "
                       "ptr @ag_srcpath)%s\n",
                       (unsigned)fi, (unsigned)fn->name_len, dsuf);
            }
            lb_fmt(out_body, "  br label %%L0%s\n", dsuf);
        }
    }

    for (pc = 0; pc < fn->code_len; pc++) {
        BcInstr ins;
        BcOp op;
        int32_t d;
        if (!an.reachable[pc]) {
            continue;
        }
        ins = fn->code[pc];
        op = (BcOp)ins.op;
        if (pc == 0 || an.edge_target[pc] || closed) {
            if (!closed && pc != 0) {
                lb_fmt(&body, "  br label %%L%u\n", (unsigned)pc);
            }
            lb_fmt(&body, "L%u:\n", (unsigned)pc);
        }
        closed = false;
        if (ctx->dbg_buf != NULL && ins.line != 0u) {
            uint32_t loc = ctx->next_mdid++;
            lb_fmt(ctx->dbg_buf,
                   "!%u = !DILocation(line: %u, column: %u, scope: !%u)\n",
                   (unsigned)loc, (unsigned)ins.line, (unsigned)ins.col,
                   (unsigned)ctx->cur_sub_mdid);
            lb_fmt(&body, ";@dbg %u\n", (unsigned)loc);
        }
        if (ctx->track_frames && ins.line != 0u && instr_may_trap(&ins)) {
            lb_fmt(&body, "  call void @ag_set_loc(i32 %u, i32 %u)\n",
                   (unsigned)ins.line, (unsigned)ins.col);
        }
        d = an.depth[pc];
        switch (op) {
        case BC_NOP:
            break;
        case BC_PUSH_I32: {
            char v[48];
            (void)snprintf(v, sizeof(v), "%d", (int32_t)(uint32_t)ins.imm);
            slot_store(ctx, (uint32_t)d, TID_I32, v);
            break;
        }
        case BC_PUSH_I64: {
            char v[48];
            (void)snprintf(v, sizeof(v), "%" PRId64, (int64_t)ins.imm);
            slot_store(ctx, (uint32_t)d, TID_I64, v);
            break;
        }
        case BC_PUSH_U32: {
            char v[48];
            (void)snprintf(v, sizeof(v), "%d", (int32_t)(uint32_t)ins.imm);
            slot_store(ctx, (uint32_t)d, TID_U32, v);
            break;
        }
        case BC_PUSH_U64: {
            char v[48];
            (void)snprintf(v, sizeof(v), "%" PRId64, (int64_t)ins.imm);
            slot_store(ctx, (uint32_t)d, TID_U64, v);
            break;
        }
        case BC_PUSH_F32: {
            uint32_t id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = bitcast i32 %d to float\n", (unsigned)id,
                   (int32_t)(uint32_t)ins.imm);
            (void)snprintf(scratch, sizeof(scratch), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)d, TID_F32, scratch);
            break;
        }
        case BC_PUSH_F64: {
            uint32_t id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = bitcast i64 %" PRId64 " to double\n",
                   (unsigned)id, (int64_t)ins.imm);
            (void)snprintf(scratch, sizeof(scratch), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)d, TID_F64, scratch);
            break;
        }
        case BC_PUSH_BOOL:
            slot_store(ctx, (uint32_t)d, TID_BOOL,
                       ins.imm != 0 ? "1" : "0");
            break;
        case BC_PUSH_STR: {
            const BcString *s = &mod->strings[ins.operand];
            uint32_t id = ctx->next_tmp;
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_str zeroinitializer, ptr "
                   "@ag_strtab_%u, 0\n",
                   (unsigned)id, (unsigned)ins.operand);
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_str %%t%u, i32 %u, 1\n",
                   (unsigned)(id + 1u), (unsigned)id,
                   (unsigned)s->len);
            ctx->next_tmp += 2u;
            (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                           (unsigned)(id + 1u));
            slot_store(ctx, (uint32_t)d, TID_STR, scratch);
            break;
        }
        case BC_LOAD: {
            TypeId lt = fn->local_types[ins.operand];
            char lp[32];
            char val[32];
            char ty[48];
            local_ptr_name(ins.operand, lp, sizeof(lp));
            (void)llvm_value_type(ctx, lt, ty, sizeof(ty));
            load_at(ctx, lp, ty, val, sizeof(val));
            slot_store(ctx, (uint32_t)d, lt, val);
            break;
        }
        case BC_STORE: {
            TypeId lt = fn->local_types[ins.operand];
            char lp[32];
            char ty[48];
            char val[32];
            local_ptr_name(ins.operand, lp, sizeof(lp));
            (void)llvm_value_type(ctx, lt, ty, sizeof(ty));
            slot_load(ctx, (uint32_t)(d - 1), lt, val, sizeof(val));
            store_at(ctx, lp, ty, val);
            break;
        }
        case BC_POP:
            break;
        case BC_GLOBAL_LOAD: {
            const BcGlobal *g = &mod->globals[ins.operand];
            TypeKind gk = (TypeKind)mod->types[g->type].kind;
            char ty[48];
            char out[32];
            (void)llvm_value_type(ctx, g->type, ty, sizeof(ty));
            if ((g->flags & BC_GLOBAL_TLS) != 0) {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = load %s, ptr @ag_g_%u, align %u\n",
                       (unsigned)id, ty, (unsigned)ins.operand,
                       (unsigned)ctx->layouts[g->type].align);
                (void)snprintf(out, sizeof(out), "%%t%u", (unsigned)id);
            } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
                if (gk == TY_F32) {
                    uint32_t id = ctx->next_tmp++;
                    lb_fmt(&body,
                           "  %%t%u = call float @rt_atomic_load_f32(ptr "
                           "@ag_g_%u)\n",
                           (unsigned)id, (unsigned)ins.operand);
                    (void)snprintf(out, sizeof(out), "%%t%u", (unsigned)id);
                } else if (gk == TY_F64) {
                    uint32_t id = ctx->next_tmp++;
                    lb_fmt(&body,
                           "  %%t%u = call double @rt_atomic_load_f64(ptr "
                           "@ag_g_%u)\n",
                           (unsigned)id, (unsigned)ins.operand);
                    (void)snprintf(out, sizeof(out), "%%t%u", (unsigned)id);
                } else {
                    uint32_t id = ctx->next_tmp++;
                    lb_fmt(&body,
                           "  %%t%u = load atomic %s, ptr @ag_g_%u seq_cst, "
                           "align %u\n",
                           (unsigned)id, ty, (unsigned)ins.operand,
                           (unsigned)ctx->layouts[g->type].align);
                    (void)snprintf(out, sizeof(out), "%%t%u", (unsigned)id);
                }
            } else {
                uint32_t id = ctx->next_tmp++;
                lb_str(&body, "  call void @rt_global_lock()\n");
                lb_fmt(&body, "  %%t%u = load %s, ptr @ag_g_%u, align 1\n",
                       (unsigned)id, ty, (unsigned)ins.operand);
                lb_str(&body, "  call void @rt_global_unlock()\n");
                (void)snprintf(out, sizeof(out), "%%t%u", (unsigned)id);
            }
            slot_store(ctx, (uint32_t)d, g->type, out);
            break;
        }
        case BC_GLOBAL_STORE: {
            const BcGlobal *g = &mod->globals[ins.operand];
            TypeKind gk = (TypeKind)mod->types[g->type].kind;
            char ty[48];
            char val[32];
            (void)llvm_value_type(ctx, g->type, ty, sizeof(ty));
            slot_load(ctx, (uint32_t)(d - 1), g->type, val, sizeof(val));
            if ((g->flags & BC_GLOBAL_TLS) != 0) {
                lb_fmt(&body,
                       "  store %s %s, ptr @ag_g_%u, align %u\n", ty, val,
                       (unsigned)ins.operand,
                       (unsigned)ctx->layouts[g->type].align);
            } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
                if (gk == TY_F32) {
                    lb_fmt(&body,
                           "  call void @rt_atomic_store_f32(ptr @ag_g_%u, "
                           "float %s)\n",
                           (unsigned)ins.operand, val);
                } else if (gk == TY_F64) {
                    lb_fmt(&body,
                           "  call void @rt_atomic_store_f64(ptr @ag_g_%u, "
                           "double %s)\n",
                           (unsigned)ins.operand, val);
                } else {
                    lb_fmt(&body,
                           "  store atomic %s %s, ptr @ag_g_%u seq_cst, "
                           "align %u\n",
                           ty, val, (unsigned)ins.operand,
                           (unsigned)ctx->layouts[g->type].align);
                }
            } else {
                lb_str(&body, "  call void @rt_global_lock()\n");
                lb_fmt(&body, "  store %s %s, ptr @ag_g_%u, align 1\n", ty,
                       val, (unsigned)ins.operand);
                lb_str(&body, "  call void @rt_global_unlock()\n");
            }
            break;
        }
        case BC_MAKE_GLOBAL_REF: {
            TypeId ref_ty =
                bc_ref_type(mod, mod->globals[ins.operand].type,
                              ins.imm != 0);
            char gp[48];
            if (ref_ty == TID_INVALID) {
                *err = "missing global reference type";
                goto fail;
            }
            (void)snprintf(gp, sizeof(gp), "@ag_g_%u",
                           (unsigned)ins.operand);
            slot_store(ctx, (uint32_t)d, ref_ty, gp);
            break;
        }
        case BC_NEG_I32: {
            char a[32];
            char r[32];
            uint32_t id;
            slot_load(ctx, (uint32_t)(d - 1), TID_I32, a, sizeof(a));
            id = ctx->next_tmp++;
            if ((ins.operand & BC_OPF_NOCHECK) != 0) {
                lb_fmt(&body, "  %%t%u = sub i32 0, %s\n", (unsigned)id, a);
            } else {
                lb_fmt(&body, "  %%t%u = call i32 @ag_chk_neg_i32(i32 %s)\n",
                       (unsigned)id, a);
            }
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 1), TID_I32, r);
            break;
        }
        case BC_NEG_I64: {
            char a[32];
            char r[32];
            uint32_t id;
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, a, sizeof(a));
            id = ctx->next_tmp++;
            if ((ins.operand & BC_OPF_NOCHECK) != 0) {
                lb_fmt(&body, "  %%t%u = sub i64 0, %s\n", (unsigned)id, a);
            } else {
                lb_fmt(&body, "  %%t%u = call i64 @ag_chk_neg_i64(i64 %s)\n",
                       (unsigned)id, a);
            }
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 1), TID_I64, r);
            break;
        }
        case BC_NEG_F32: {
            char a[32];
            char r[32];
            uint32_t id, b;
            slot_load(ctx, (uint32_t)(d - 1), TID_F32, a, sizeof(a));
            b = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = bitcast float %s to i32\n", (unsigned)b,
                   a);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = xor i32 %%t%u, -2147483648\n",
                   (unsigned)id, (unsigned)b);
            b = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = bitcast i32 %%t%u to float\n",
                   (unsigned)b, (unsigned)id);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)b);
            slot_store(ctx, (uint32_t)(d - 1), TID_F32, r);
            break;
        }
        case BC_NEG_F64: {
            char a[32];
            char r[32];
            uint32_t id, b;
            slot_load(ctx, (uint32_t)(d - 1), TID_F64, a, sizeof(a));
            b = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = bitcast double %s to i64\n",
                   (unsigned)b, a);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = xor i64 %%t%u, -9223372036854775808\n",
                   (unsigned)id, (unsigned)b);
            b = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = bitcast i64 %%t%u to double\n",
                   (unsigned)b, (unsigned)id);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)b);
            slot_store(ctx, (uint32_t)(d - 1), TID_F64, r);
            break;
        }
        case BC_NOT_BOOL: {
            char a[32];
            char r[32];
            slot_load(ctx, (uint32_t)(d - 1), TID_BOOL, a, sizeof(a));
            uint32_t id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = xor i8 %s, 1\n", (unsigned)id, a);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 1), TID_BOOL, r);
            break;
        }
        case BC_BITNOT_I32: case BC_BITNOT_U32: {
            TypeId ty = op == BC_BITNOT_I32 ? TID_I32 : TID_U32;
            char a[32];
            char r[32];
            slot_load(ctx, (uint32_t)(d - 1), ty, a, sizeof(a));
            uint32_t id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = xor i32 %s, -1\n", (unsigned)id, a);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 1), ty, r);
            break;
        }
        case BC_BITNOT_I64: case BC_BITNOT_U64: {
            TypeId ty = op == BC_BITNOT_I64 ? TID_I64 : TID_U64;
            char a[32];
            char r[32];
            slot_load(ctx, (uint32_t)(d - 1), ty, a, sizeof(a));
            uint32_t id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = xor i64 %s, -1\n", (unsigned)id, a);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 1), ty, r);
            break;
        }
        case BC_EQ_BOOL: case BC_NE_BOOL: {
            char a[32];
            char b[32];
            char r[32];
            uint32_t cid, zid;
            slot_load(ctx, (uint32_t)(d - 2), TID_BOOL, a, sizeof(a));
            slot_load(ctx, (uint32_t)(d - 1), TID_BOOL, b, sizeof(b));
            cid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp %s i8 %s, %s\n", (unsigned)cid,
                   op == BC_EQ_BOOL ? "eq" : "ne", a, b);
            zid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = zext i1 %%t%u to i8\n", (unsigned)zid,
                   (unsigned)cid);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)zid);
            slot_store(ctx, (uint32_t)(d - 2), TID_BOOL, r);
            break;
        }
        case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32: {
            const char *h = op == BC_ADD_F32 ? "ag_fadd_f32"
                          : op == BC_SUB_F32 ? "ag_fsub_f32"
                          : op == BC_MUL_F32 ? "ag_fmul_f32" : "ag_fdiv_f32";
            char a[32];
            char b[32];
            char r[32];
            uint32_t id;
            slot_load(ctx, (uint32_t)(d - 2), TID_F32, a, sizeof(a));
            slot_load(ctx, (uint32_t)(d - 1), TID_F32, b, sizeof(b));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = call float @%s(float %s, float %s)\n",
                   (unsigned)id, h, a, b);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 2), TID_F32, r);
            break;
        }
        case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64: {
            const char *h = op == BC_ADD_F64 ? "ag_fadd_f64"
                          : op == BC_SUB_F64 ? "ag_fsub_f64"
                          : op == BC_MUL_F64 ? "ag_fmul_f64" : "ag_fdiv_f64";
            char a[32];
            char b[32];
            char r[32];
            uint32_t id;
            slot_load(ctx, (uint32_t)(d - 2), TID_F64, a, sizeof(a));
            slot_load(ctx, (uint32_t)(d - 1), TID_F64, b, sizeof(b));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = call double @%s(double %s, double %s)\n",
                   (unsigned)id, h, a, b);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 2), TID_F64, r);
            break;
        }
        case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
        case BC_GT_F32: case BC_GE_F32:
        case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
        case BC_GT_F64: case BC_GE_F64: {
            bool is32 = op == BC_EQ_F32 || op == BC_NE_F32 ||
                        op == BC_LT_F32 || op == BC_LE_F32 ||
                        op == BC_GT_F32 || op == BC_GE_F32;
            const char *ty = is32 ? "float" : "double";
            TypeId tid = is32 ? TID_F32 : TID_F64;
            const char *pred;
            char a[32];
            char b[32];
            char r[32];
            uint32_t cid, zid;
            switch (op) {
            case BC_EQ_F32: case BC_EQ_F64: pred = "oeq"; break;
            case BC_NE_F32: case BC_NE_F64: pred = "une"; break;
            case BC_LT_F32: case BC_LT_F64: pred = "olt"; break;
            case BC_LE_F32: case BC_LE_F64: pred = "ole"; break;
            case BC_GT_F32: case BC_GT_F64: pred = "ogt"; break;
            default: pred = "oge"; break;
            }
            slot_load(ctx, (uint32_t)(d - 2), tid, a, sizeof(a));
            slot_load(ctx, (uint32_t)(d - 1), tid, b, sizeof(b));
            cid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = fcmp %s %s %s, %s\n", (unsigned)cid,
                   pred, ty, a, b);
            zid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = zext i1 %%t%u to i8\n", (unsigned)zid,
                   (unsigned)cid);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)zid);
            slot_store(ctx, (uint32_t)(d - 2), TID_BOOL, r);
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
        case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
        case BC_GT_I32: case BC_GE_I32:
        case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
        case BC_GT_I64: case BC_GE_I64:
        case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
        case BC_GT_U32: case BC_GE_U32:
        case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
        case BC_GT_U64: case BC_GE_U64: {
            TypeId bt;
            bool is_cmp;
            (void)binary_type(op, &bt, &is_cmp);
            if (is_cmp) {
                const char *ty = (bt == TID_I32 || bt == TID_U32) ? "i32"
                                                                    : "i64";
                const char *pred;
                char a[32];
                char b[32];
                char r[32];
                uint32_t cid, zid;
                bool sign = bt == TID_I32 || bt == TID_I64;
                switch (op) {
                case BC_EQ_I32: case BC_EQ_I64:
                case BC_EQ_U32: case BC_EQ_U64: pred = "eq"; break;
                case BC_NE_I32: case BC_NE_I64:
                case BC_NE_U32: case BC_NE_U64: pred = "ne"; break;
                case BC_LT_I32: case BC_LT_I64: pred = "slt"; break;
                case BC_LT_U32: case BC_LT_U64: pred = "ult"; break;
                case BC_LE_I32: case BC_LE_I64: pred = "sle"; break;
                case BC_LE_U32: case BC_LE_U64: pred = "ule"; break;
                case BC_GT_I32: case BC_GT_I64: pred = "sgt"; break;
                case BC_GT_U32: case BC_GT_U64: pred = "ugt"; break;
                default:
                    if (sign) pred = op == BC_GE_I32 || op == BC_GE_I64
                                         ? "sge" : "uge";
                    else pred = op == BC_GE_U32 || op == BC_GE_U64
                                    ? "uge" : "uge";
                    break;
                }
                slot_load(ctx, (uint32_t)(d - 2), bt, a, sizeof(a));
                slot_load(ctx, (uint32_t)(d - 1), bt, b, sizeof(b));
                cid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp %s %s %s, %s\n",
                       (unsigned)cid, pred, ty, a, b);
                zid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = zext i1 %%t%u to i8\n",
                       (unsigned)zid, (unsigned)cid);
                (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)zid);
                slot_store(ctx, (uint32_t)(d - 2), TID_BOOL, r);
                break;
            }
            {
                const char *ty = (bt == TID_I32 || bt == TID_U32) ? "i32"
                                                                    : "i64";
                bool nocheck = (ins.operand & BC_OPF_NOCHECK) != 0;
                bool want_float = false;
                (void)want_float;
                const char *helper = NULL;
                char a[32];
                char b[32];
                char r[32];
                uint32_t id;
                const char *opname = NULL;
                (void)opname;
                switch (op) {
                case BC_ADD_I32: helper = "ag_chk_add_i32"; break;
                case BC_SUB_I32: helper = "ag_chk_sub_i32"; break;
                case BC_MUL_I32: helper = "ag_chk_mul_i32"; break;
                case BC_DIV_I32: helper = "ag_chk_div_i32"; break;
                case BC_MOD_I32: helper = "ag_chk_mod_i32"; break;
                case BC_ADD_I64: helper = "ag_chk_add_i64"; break;
                case BC_SUB_I64: helper = "ag_chk_sub_i64"; break;
                case BC_MUL_I64: helper = "ag_chk_mul_i64"; break;
                case BC_DIV_I64: helper = "ag_chk_div_i64"; break;
                case BC_MOD_I64: helper = "ag_chk_mod_i64"; break;
                case BC_DIV_U32: helper = "ag_chk_div_u32"; break;
                case BC_MOD_U32: helper = "ag_chk_mod_u32"; break;
                case BC_DIV_U64: helper = "ag_chk_div_u64"; break;
                case BC_MOD_U64: helper = "ag_chk_mod_u64"; break;
                default: break;
                }
                slot_load(ctx, (uint32_t)(d - 2), bt, a, sizeof(a));
                slot_load(ctx, (uint32_t)(d - 1), bt, b, sizeof(b));
                id = ctx->next_tmp++;
                {
                    bool unsigned_op = bt == TID_U32 || bt == TID_U64;
                    bool is_div = op == BC_DIV_I32 || op == BC_DIV_I64 ||
                                  op == BC_DIV_U32 || op == BC_DIV_U64;
                    bool is_mod = op == BC_MOD_I32 || op == BC_MOD_I64 ||
                                  op == BC_MOD_U32 || op == BC_MOD_U64;
                    if (helper != NULL && !nocheck) {
                        lb_fmt(&body,
                               "  %%t%u = call %s @%s(%s %s, %s %s)\n",
                               (unsigned)id, ty, helper, ty, a, ty, b);
                    } else if (nocheck && (is_div || is_mod)) {
                        const char *cop = unsigned_op
                            ? (is_div ? "udiv" : "urem")
                            : (is_div ? "sdiv" : "srem");
                        lb_fmt(&body, "  %%t%u = %s %s %s, %s\n",
                               (unsigned)id, cop, ty, a, b);
                    } else {
                        const char *cop;
                        if (op == BC_ADD_I32 || op == BC_ADD_I64 ||
                            op == BC_ADD_U32 || op == BC_ADD_U64) {
                            cop = "add";
                        } else if (op == BC_SUB_I32 || op == BC_SUB_I64 ||
                                   op == BC_SUB_U32 || op == BC_SUB_U64) {
                            cop = "sub";
                        } else {
                            cop = "mul";
                        }
                        lb_fmt(&body, "  %%t%u = %s %s %s, %s\n",
                               (unsigned)id, cop, ty, a, b);
                    }
                }
                (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
                slot_store(ctx, (uint32_t)(d - 2), bt, r);
            }
            break;
        }
        case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
        case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
        case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
        case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64: {
            TypeId bt;
            bool is_cmp;
            const char *cop;
            const char *ty;
            char a[32];
            char b[32];
            char r[32];
            uint32_t id;
            (void)binary_type(op, &bt, &is_cmp);
            ty = (bt == TID_I32 || bt == TID_U32) ? "i32" : "i64";
            if (op == BC_AND_I32 || op == BC_AND_I64 ||
                op == BC_AND_U32 || op == BC_AND_U64) {
                cop = "and";
            } else if (op == BC_OR_I32 || op == BC_OR_I64 ||
                       op == BC_OR_U32 || op == BC_OR_U64) {
                cop = "or";
            } else {
                cop = "xor";
            }
            slot_load(ctx, (uint32_t)(d - 2), bt, a, sizeof(a));
            slot_load(ctx, (uint32_t)(d - 1), bt, b, sizeof(b));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = %s %s %s, %s\n", (unsigned)id, cop, ty,
                   a, b);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 2), bt, r);
            break;
        }
        case BC_SHL_I32: case BC_SHL_I64: case BC_SHL_U32: case BC_SHL_U64:
        case BC_SHR_I32: case BC_SHR_I64: case BC_SHR_U32: case BC_SHR_U64: {
            TypeId bt;
            bool is_cmp;
            const char *h;
            const char *ty;
            char a[32];
            char b[32];
            char r[32];
            uint32_t id;
            (void)binary_type(op, &bt, &is_cmp);
            ty = (bt == TID_I32 || bt == TID_U32) ? "i32" : "i64";
            switch (op) {
            case BC_SHL_I32: h = "ag_shl_i32"; break;
            case BC_SHL_I64: h = "ag_shl_i64"; break;
            case BC_SHL_U32: h = "ag_shl_u32"; break;
            case BC_SHL_U64: h = "ag_shl_u64"; break;
            case BC_SHR_I32: h = "ag_shr_i32"; break;
            case BC_SHR_I64: h = "ag_shr_i64"; break;
            case BC_SHR_U32: h = "ag_shr_u32"; break;
            default: h = "ag_shr_u64"; break;
            }
            slot_load(ctx, (uint32_t)(d - 2), bt, a, sizeof(a));
            slot_load(ctx, (uint32_t)(d - 1), bt, b, sizeof(b));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = call %s @%s(%s %s, %s %s)\n",
                   (unsigned)id, ty, h, ty, a, ty, b);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 2), bt, r);
            break;
        }
        case BC_JMP:
            lb_fmt(&body, "  br label %%L%u\n", (unsigned)ins.operand);
            closed = true;
            break;
        case BC_JMP_IF_FALSE:
        case BC_JMP_IF_TRUE: {
            char cond[32];
            uint32_t cid = ctx->next_tmp++;
            slot_load(ctx, (uint32_t)(d - 1), TID_BOOL, cond, sizeof(cond));
            lb_fmt(&body, "  %%t%u = trunc i8 %s to i1\n", (unsigned)cid, cond);
            if (op == BC_JMP_IF_TRUE) {
                lb_fmt(&body,
                       "  br i1 %%t%u, label %%L%u, label %%L%u\n",
                       (unsigned)cid, (unsigned)ins.operand,
                       (unsigned)(pc + 1u));
            } else {
                lb_fmt(&body,
                       "  br i1 %%t%u, label %%L%u, label %%L%u\n",
                       (unsigned)cid, (unsigned)(pc + 1u),
                       (unsigned)ins.operand);
            }
            closed = true;
            break;
        }
        case BC_CALL: {
            const BcFunction *callee = &mod->funcs[ins.operand];
            uint32_t base = (uint32_t)(d - (int32_t)callee->nparams);
            if ((callee->flags & BC_FUNC_EXTERN) != 0) {
                LBuf sym;
                bool ok;
                lb_init(&sym);
                lb_str(&sym, "@");
                lb_bytes(&sym, callee->name, callee->name_len);
                if (sym.failed || sym.data == NULL) {
                    lb_free(&sym);
                    *err = "out of memory emitting external call";
                    goto fail;
                }
                ok = emit_c_abi_call_in_body(
                    ctx, &body, callee->local_types, callee->nparams,
                    callee->ret_type, sym.data, base, base, err);
                lb_free(&sym);
                if (!ok) {
                    goto fail;
                }
                break;
            }
            {
                char (*args)[32];
                uint32_t k;
                char rt[48];
                args = (char (*)[32])calloc(callee->nparams == 0 ? 1u
                                                                 : callee->nparams,
                                            sizeof(*args));
                if (args == NULL) {
                    *err = "out of memory emitting call";
                    goto fail;
                }
                for (k = 0; k < callee->nparams; k++) {
                    TypeId pt = callee->local_types[k];
                    char ty[48];
                    (void)llvm_param_type(ctx, pt, ty, sizeof(ty));
                    slot_load(ctx, base + k, pt, args[k], sizeof(args[k]));
                }
                (void)llvm_value_type(ctx, callee->ret_type, rt, sizeof(rt));
                if (callee->ret_type == TID_VOID) {
                    lb_str(&body, "  call void @");
                    emit_fn_symbol(&body, mod, ins.operand);
                    lb_str(&body, "(");
                } else {
                    uint32_t rid = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = call %s @", (unsigned)rid, rt);
                    emit_fn_symbol(&body, mod, ins.operand);
                    lb_str(&body, "(");
                    (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                                   (unsigned)rid);
                }
                for (k = 0; k < callee->nparams; k++) {
                    char pty[48];
                    (void)llvm_param_type(ctx, callee->local_types[k], pty,
                                          sizeof(pty));
                    lb_fmt(&body, "%s%s %s", k == 0 ? "" : ", ", pty,
                           args[k]);
                }
                lb_str(&body, ")\n");
                free(args);
                if (callee->ret_type != TID_VOID) {
                    slot_store(ctx, base, callee->ret_type, scratch);
                }
            }
            break;
        }
        case BC_PUSH_FN: {
            TypeId ft = (TypeId)ins.imm;
            char sym[48];
            if ((size_t)ins.operand >= (size_t)mod->nfuncs ||
                (size_t)ft >= (size_t)mod->ntypes) {
                *err = "invalid function reference in LLVM backend";
                goto fail;
            }
            (void)snprintf(sym, sizeof(sym), "@ag_cb_trampoline_%u",
                           (unsigned)ins.operand);
            slot_store(ctx, (uint32_t)d, ft, sym);
            break;
        }
        case BC_CALL_INDIRECT: {
            const BcTypeDef *ftd;
            uint32_t nargs;
            uint32_t base;
            char fnp[32];
            uint32_t cid;
            if ((size_t)ins.operand >= (size_t)mod->ntypes) {
                *err = "invalid indirect call type in LLVM backend";
                goto fail;
            }
            ftd = &mod->types[ins.operand];
            if (ftd->kind != (uint32_t)TY_FN_PTR) {
                *err = "invalid indirect call type in LLVM backend";
                goto fail;
            }
            nargs = ftd->nfields;
            base = (uint32_t)(d - (int32_t)nargs - 1);
            slot_load(ctx, base, (TypeId)ins.operand, fnp, sizeof(fnp));
            cid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp eq ptr %s, null\n", (unsigned)cid,
                   fnp);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %%t%u, i32 15)\n",
                   (unsigned)cid);
            if (!emit_c_abi_call_in_body(ctx, &body, ftd->field_types,
                                         nargs, ftd->base, fnp, base + 1u,
                                         base, err)) {
                goto fail;
            }
            break;
        }
        case BC_MAKE_CLOSURE: {
            uint32_t target = ins.operand;
            TypeId ft = BC_CLOSURE_IMM_TYPE(ins.imm);
            uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins.imm);
            uint32_t base = (uint32_t)(d - (int32_t)ncap);
            const LlvmClosureInfo *info;
            const BcFunction *target_fn;
            char env[32];
            char invoke_sym[48];
            uint32_t cj;
            if ((size_t)target >= (size_t)mod->nfuncs ||
                (size_t)ft >= (size_t)mod->ntypes) {
                *err = "invalid closure creation in LLVM backend";
                goto fail;
            }
            info = &ctx->closures[target];
            if (!info->used || info->ncap != ncap || info->ftype != ft) {
                *err = "invalid closure creation in LLVM backend";
                goto fail;
            }
            target_fn = &mod->funcs[target];
            if (ncap == 0) {
                (void)snprintf(env, sizeof(env), "null");
            } else {
                uint32_t aid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call ptr @rt_box_alloc(i64 %u)\n",
                       (unsigned)aid, (unsigned)info->env_size);
                (void)snprintf(env, sizeof(env), "%%t%u", (unsigned)aid);
                for (cj = 0; cj < ncap; cj++) {
                    TypeId ct = target_fn->local_types[info->nexp + cj];
                    char ty[48];
                    char val[32];
                    char addr[32];
                    (void)llvm_value_type(ctx, ct, ty, sizeof(ty));
                    slot_load(ctx, base + cj, ct, val, sizeof(val));
                    emit_gep_offset(ctx, env, info->env_offsets[cj], addr,
                                    sizeof(addr));
                    store_at(ctx, addr, ty, val);
                }
            }
            (void)snprintf(invoke_sym, sizeof(invoke_sym),
                           "@ag_invoke_%u", (unsigned)target);
            {
                uint32_t a = ctx->next_tmp++;
                uint32_t b = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = insertvalue %%ag_fn zeroinitializer, ptr %s, "
                       "0\n",
                       (unsigned)a, invoke_sym);
                lb_fmt(&body,
                       "  %%t%u = insertvalue %%ag_fn %%t%u, ptr %s, 1\n",
                       (unsigned)b, (unsigned)a, env);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)b);
                slot_store(ctx, base, ft, scratch);
            }
            break;
        }
        case BC_CALL_FN: {
            TypeId ft = (TypeId)ins.operand;
            const BcTypeDef *ftd;
            uint32_t np;
            uint32_t fn_slot;
            uint32_t base;
            uint32_t j;
            char fnval[32];
            char invoke[32];
            char env[32];
            char argsptr[32];
            char retptr[32];
            if ((size_t)ft >= (size_t)mod->ntypes ||
                mod->types[ft].kind != (uint32_t)TY_FN) {
                *err = "invalid function value call in LLVM backend";
                goto fail;
            }
            ftd = &mod->types[ft];
            np = ftd->nfields;
            fn_slot = (uint32_t)(d - 1);
            base = (uint32_t)(d - 1 - (int32_t)np);
            slot_load(ctx, fn_slot, ft, fnval, sizeof(fnval));
            {
                uint32_t iid = ctx->next_tmp++;
                uint32_t eid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = extractvalue %%ag_fn %s, 0\n",
                       (unsigned)iid, fnval);
                lb_fmt(&body, "  %%t%u = extractvalue %%ag_fn %s, 1\n",
                       (unsigned)eid, fnval);
                (void)snprintf(invoke, sizeof(invoke), "%%t%u",
                               (unsigned)iid);
                (void)snprintf(env, sizeof(env), "%%t%u", (unsigned)eid);
            }
            if (np == 0) {
                (void)snprintf(argsptr, sizeof(argsptr), "null");
            } else {
                (void)snprintf(argsptr, sizeof(argsptr), "%%ag_args");
                for (j = 0; j < np; j++) {
                    char addr[32];
                    uint32_t gid = ctx->next_tmp++;
                    slot_ptr(ctx, base + j, addr, sizeof(addr));
                    lb_fmt(&body,
                           "  %%t%u = getelementptr i8, ptr %%ag_args, i64 "
                           "%llu\n",
                           (unsigned)gid, (unsigned long long)j * 8u);
                    lb_fmt(&body,
                           "  store ptr %s, ptr %%t%u, align 8\n", addr,
                           (unsigned)gid);
                }
            }
            if (ftd->base == TID_VOID) {
                (void)snprintf(retptr, sizeof(retptr), "null");
            } else {
                (void)snprintf(retptr, sizeof(retptr), "%%ag_ret");
            }
            lb_fmt(&body,
                   "  call void %s(ptr %s, ptr %s, ptr %s)\n", invoke, env,
                   argsptr, retptr);
            if (ftd->base != TID_VOID) {
                char rt[48];
                char rv[32];
                (void)llvm_value_type(ctx, ftd->base, rt, sizeof(rt));
                load_at(ctx, "%ag_ret", rt, rv, sizeof(rv));
                slot_store(ctx, base, ftd->base, rv);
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
                *err = "invalid builtin shape while emitting LLVM IR";
                goto fail;
            }
            base = (uint32_t)(d - (int32_t)np);
            h = (TypeId)BC_BUILTIN_IMM_H(ins.imm);
            aux = BC_BUILTIN_IMM_AUX(ins.imm);
            t = bc_builtin_is_generic_shape(ins.operand) &&
                        ins.operand != (uint32_t)BI_ATOMIC_FENCE_ORD
                    ? bc_handle_payload(mod, h)
                    : TID_INVALID;
            switch ((BuiltinId)ins.operand) {
            case BI_PRINT_I32: {
                char v[32];
                slot_load(ctx, base, TID_I32, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_i32(i32 %s)\n", v);
                break;
            }
            case BI_PRINT_I64: {
                char v[32];
                slot_load(ctx, base, TID_I64, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_i64(i64 %s)\n", v);
                break;
            }
            case BI_PRINT_U32: {
                char v[32];
                slot_load(ctx, base, TID_U32, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_u32(i32 %s)\n", v);
                break;
            }
            case BI_PRINT_U64: {
                char v[32];
                slot_load(ctx, base, TID_U64, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_u64(i64 %s)\n", v);
                break;
            }
            case BI_PRINT_F32: {
                char v[32];
                slot_load(ctx, base, TID_F32, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_f32(float %s)\n", v);
                break;
            }
            case BI_PRINT_F64: {
                char v[32];
                slot_load(ctx, base, TID_F64, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_f64(double %s)\n", v);
                break;
            }
            case BI_PRINT_STR: {
                char sv[32];
                char p[32];
                char n[32];
                slot_load(ctx, base, TID_STR, sv, sizeof(sv));
                extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
                lb_fmt(&body, "  call void @rt_print_str(ptr %s, i32 %s)\n",
                       p, n);
                break;
            }
            case BI_PRINT_BOOL: {
                char v[32];
                slot_load(ctx, base, TID_BOOL, v, sizeof(v));
                lb_fmt(&body, "  call void @rt_print_bool(i8 %s)\n", v);
                break;
            }
            case BI_PRINT_NL:
                lb_str(&body, "  call void @rt_print_nl()\n");
                break;
            case BI_EPRINT_STR: {
                char sv[32];
                char p[32];
                char n[32];
                char n64[32];
                uint32_t mid, zid;
                slot_load(ctx, base, TID_STR, sv, sizeof(sv));
                extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
                mid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = and i32 %s, 2147483647\n",
                       (unsigned)mid, n);
                zid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = zext i32 %%t%u to i64\n",
                       (unsigned)zid, (unsigned)mid);
                (void)snprintf(n64, sizeof(n64), "%%t%u", (unsigned)zid);
                lb_fmt(&body, "  call i8 @rt_write_stderr(ptr %s, i64 %s)\n",
                       p, n64);
                break;
            }
            case BI_EPRINT_NL:
                lb_str(&body,
                       "  call i8 @rt_write_stderr(ptr @ag_nl, i64 1)\n");
                break;
            case BI_CHAN_CREATE: {
                char cap[32];
                uint32_t esize = 0;
                uint32_t id;
                (void)emit_type_size(ctx, t, &esize);
                slot_load(ctx, base, TID_I32, cap, sizeof(cap));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call ptr @rt_chan_create_typed(i32 %s, "
                       "i32 %u)\n",
                       (unsigned)id, cap, (unsigned)esize);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, h, scratch);
                break;
            }
            case BI_CHAN_SEND: case BI_CHAN_TRY_SEND: {
                char ch[32];
                char addr[32];
                uint32_t id;
                TypeId vt = stack_type_before(&an, pc, (uint32_t)d,
                                              (int32_t)(base + 1u));
                slot_load(ctx, base, h, ch, sizeof(ch));
                slot_ptr(ctx, base + 1u, addr, sizeof(addr));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @%s(ptr %s, ptr %s)\n",
                       (unsigned)id,
                       ins.operand == (uint32_t)BI_CHAN_SEND
                           ? "rt_chan_send_bytes" : "rt_chan_try_send_bytes",
                       ch, addr);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                (void)vt;
                break;
            }
            case BI_CHAN_RECV: case BI_CHAN_TRY_RECV: {
                char ch[32];
                char outp[32];
                uint32_t id;
                slot_load(ctx, base, h, ch, sizeof(ch));
                slot_load_raw(ctx, base + 1u, "ptr", outp, sizeof(outp));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @%s(ptr %s, ptr %s)\n",
                       (unsigned)id,
                       ins.operand == (uint32_t)BI_CHAN_RECV
                           ? "rt_chan_recv_bytes" : "rt_chan_try_recv_bytes",
                       ch, outp);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_CHAN_CLOSE: {
                char ch[32];
                slot_load(ctx, base, h, ch, sizeof(ch));
                lb_fmt(&body, "  call void @rt_chan_close(ptr %s)\n", ch);
                break;
            }
            case BI_CHAN_IS_CLOSED: {
                char ch[32];
                uint32_t id;
                slot_load(ctx, base, h, ch, sizeof(ch));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_chan_is_closed(ptr %s)\n",
                       (unsigned)id, ch);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_MUTEX_CREATE: {
                if (h == (uint32_t)TID_MUTEX) {
                    uint32_t id = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = call ptr @rt_mutex_create()\n",
                           (unsigned)id);
                    (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                                   (unsigned)id);
                    slot_store(ctx, base, h, scratch);
                } else {
                    uint32_t psize = 0;
                    char addr[32];
                    uint32_t id;
                    (void)emit_type_size(ctx, t, &psize);
                    slot_ptr(ctx, base, addr, sizeof(addr));
                    id = ctx->next_tmp++;
                    lb_fmt(&body,
                           "  %%t%u = call ptr @rt_mutex_create_payload("
                           "i64 %u, ptr %s)\n",
                           (unsigned)id, (unsigned)psize, addr);
                    (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                                   (unsigned)id);
                    slot_store(ctx, base, h, scratch);
                }
                break;
            }
            case BI_MUTEX_LOCK: case BI_MUTEX_UNLOCK: {
                char m[32];
                slot_load(ctx, base, h, m, sizeof(m));
                lb_fmt(&body, "  call void @%s(ptr %s)\n",
                       ins.operand == (uint32_t)BI_MUTEX_LOCK
                           ? "rt_mutex_lock" : "rt_mutex_unlock", m);
                break;
            }
            case BI_MUTEX_GET: {
                char m[32];
                char out[32];
                slot_load(ctx, base, h, m, sizeof(m));
                slot_load_raw(ctx, base + 1u, "ptr", out, sizeof(out));
                lb_fmt(&body,
                       "  call void @rt_mutex_get(ptr %s, ptr %s)\n", m, out);
                break;
            }
            case BI_MUTEX_SWAP: {
                char m[32];
                char inb[32];
                char outb[32];
                slot_load(ctx, base, h, m, sizeof(m));
                slot_ptr(ctx, base + 1u, inb, sizeof(inb));
                slot_ptr(ctx, base, outb, sizeof(outb));
                lb_fmt(&body,
                       "  call void @rt_mutex_swap(ptr %s, ptr %s, ptr %s)\n",
                       m, inb, outb);
                break;
            }
            case BI_ATOMIC_CREATE: {
                char bits[32];
                uint32_t id;
                unsigned width = atomic_width(t);
                if (width == 0u) {
                    *err = "invalid atomic payload type";
                    goto fail;
                }
                scalar_bits_load(ctx, base, t, bits, sizeof(bits));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call ptr @rt_atomic_create_typed(i64 %s, "
                       "i32 %u)\n",
                       (unsigned)id, bits, (unsigned)width);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, h, scratch);
                break;
            }
            case BI_ATOMIC_LOAD:
            case BI_ATOMIC_LOAD_ORD: {
                int order = ins.operand == (uint32_t)BI_ATOMIC_LOAD
                                ? 4 : (int)aux;
                unsigned aw = atomic_width(t);
                char aptr[32];
                char bits[32];
                uint32_t id;
                if (aw == 0u) {
                    *err = "invalid atomic payload type";
                    goto fail;
                }
                slot_load(ctx, base, h, aptr, sizeof(aptr));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_atomic_load_ord(ptr %s, "
                       "i32 %d)\n",
                       (unsigned)id, aptr, order);
                (void)snprintf(bits, sizeof(bits), "%%t%u", (unsigned)id);
                scalar_bits_store(ctx, base, t, bits);
                break;
            }
            case BI_ATOMIC_STORE:
            case BI_ATOMIC_STORE_ORD: {
                int order = ins.operand == (uint32_t)BI_ATOMIC_STORE
                                ? 4 : (int)aux;
                unsigned aw = atomic_width(t);
                char aptr[32];
                char bits[32];
                if (aw == 0u) {
                    *err = "invalid atomic payload type";
                    goto fail;
                }
                slot_load(ctx, base, h, aptr, sizeof(aptr));
                scalar_bits_load(ctx, base + 1u, t, bits, sizeof(bits));
                lb_fmt(&body,
                       "  call void @rt_atomic_store_ord(ptr %s, i64 %s, "
                       "i32 %d)\n",
                       aptr, bits, order);
                break;
            }
            case BI_ATOMIC_ADD:
            case BI_ATOMIC_ADD_ORD: {
                int order = ins.operand == (uint32_t)BI_ATOMIC_ADD
                                ? 4 : (int)aux;
                unsigned aw = atomic_width(t);
                char aptr[32];
                char bits[32];
                char rbits[32];
                uint32_t id;
                if (aw == 0u) {
                    *err = "invalid atomic payload type";
                    goto fail;
                }
                slot_load(ctx, base, h, aptr, sizeof(aptr));
                scalar_bits_load(ctx, base + 1u, t, bits, sizeof(bits));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_atomic_add_ord(ptr %s, "
                       "i64 %s, i32 %d)\n",
                       (unsigned)id, aptr, bits, order);
                (void)snprintf(rbits, sizeof(rbits), "%%t%u", (unsigned)id);
                scalar_bits_store(ctx, base, t, rbits);
                break;
            }
            case BI_ATOMIC_CAS:
            case BI_ATOMIC_CAS_ORD: {
                int order = ins.operand == (uint32_t)BI_ATOMIC_CAS
                                ? 4 : (int)aux;
                unsigned aw = atomic_width(t);
                char aptr[32];
                char eb[32];
                char db[32];
                char rbits[32];
                uint32_t id;
                if (aw == 0u) {
                    *err = "invalid atomic payload type";
                    goto fail;
                }
                slot_load(ctx, base, h, aptr, sizeof(aptr));
                scalar_bits_load(ctx, base + 1u, t, eb, sizeof(eb));
                scalar_bits_load(ctx, base + 2u, t, db, sizeof(db));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_atomic_cas_ord(ptr %s, "
                       "i64 %s, i64 %s, i32 %d)\n",
                       (unsigned)id, aptr, eb, db, order);
                (void)snprintf(rbits, sizeof(rbits), "%%t%u", (unsigned)id);
                scalar_bits_store(ctx, base, t, rbits);
                break;
            }
            case BI_ATOMIC_FENCE_ORD:
                lb_fmt(&body, "  call void @rt_atomic_fence_ord(i32 %d)\n",
                       (int)aux);
                break;
            case BI_ATOMIC_WAIT: {
                char aptr[32];
                char bits[32];
                char to[32];
                uint32_t id;
                slot_load(ctx, base, h, aptr, sizeof(aptr));
                scalar_bits_load(ctx, base + 1u, t, bits, sizeof(bits));
                slot_load(ctx, base + 2u, TID_I64, to, sizeof(to));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_atomic_wait(ptr %s, i64 %s, "
                       "i64 %s)\n",
                       (unsigned)id, aptr, bits, to);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_ATOMIC_WAKE_ONE:
            case BI_ATOMIC_WAKE_ALL: {
                char aptr[32];
                slot_load(ctx, base, h, aptr, sizeof(aptr));
                lb_fmt(&body, "  call void @%s(ptr %s)\n",
                       ins.operand == (uint32_t)BI_ATOMIC_WAKE_ONE
                           ? "rt_atomic_wake_one" : "rt_atomic_wake_all",
                       aptr);
                break;
            }
            case BI_JOIN:
            case BI_AWAIT: {
                char th[32];
                slot_load(ctx, base, TID_THREAD, th, sizeof(th));
                lb_fmt(&body, "  call void @rt_thread_join(ptr %s)\n", th);
                break;
            }
            case BI_DETACH: {
                char th[32];
                slot_load(ctx, base, TID_THREAD, th, sizeof(th));
                lb_fmt(&body, "  call void @rt_thread_detach(ptr %s)\n", th);
                break;
            }
            case BI_TASK_CANCEL: {
                char outer[32];
                char inner[32];
                uint32_t id;
                slot_load(ctx, base, TID_THREAD, outer, sizeof(outer));
                load_at(ctx, outer, "ptr", inner, sizeof(inner));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_task_cancel(ptr %s)\n",
                       (unsigned)id, inner);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_TASK_CANCELLED: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_task_cancelled()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_TASK_SLEEP_MS: {
                char ms[32];
                uint32_t id;
                slot_load(ctx, base, TID_I64, ms, sizeof(ms));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_task_sleep_ms(i64 %s)\n",
                       (unsigned)id, ms);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_TASK_SET_WORKERS: {
                char w[32];
                slot_load(ctx, base, TID_I32, w, sizeof(w));
                lb_fmt(&body,
                       "  call void @rt_task_set_workers(i32 %s)\n", w);
                break;
            }
            case BI_THREAD_YIELD:
                lb_str(&body, "  call void @rt_thread_yield()\n");
                break;
            case BI_STR_LEN: {
                char sv[32];
                char p[32];
                char n[32];
                uint32_t mid, id;
                slot_load(ctx, base, TID_STR, sv, sizeof(sv));
                extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
                mid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = and i32 %s, 2147483647\n",
                       (unsigned)mid, n);
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = zext i32 %%t%u to i64\n", (unsigned)id,
                       (unsigned)mid);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_STR_BYTE: {
                char sv[32];
                char p[32];
                char n[32];
                char idx[32];
                uint32_t am, a1, a2, a3, a4, a5, a6, a7;
                slot_load(ctx, base, TID_STR, sv, sizeof(sv));
                extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
                slot_load(ctx, base + 1u, TID_I64, idx, sizeof(idx));
                am = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = and i32 %s, 2147483647\n",
                       (unsigned)am, n);
                a1 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)a1,
                       idx);
                a2 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = zext i32 %%t%u to i64\n", (unsigned)a2,
                       (unsigned)am);
                a3 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp uge i64 %s, %%t%u\n",
                       (unsigned)a3, idx, (unsigned)a2);
                a4 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp eq ptr %s, null\n",
                       (unsigned)a4, p);
                a5 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = or i1 %%t%u, %%t%u\n", (unsigned)a5,
                       (unsigned)a1, (unsigned)a3);
                a6 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = or i1 %%t%u, %%t%u\n", (unsigned)a6,
                       (unsigned)a5, (unsigned)a4);
                lb_fmt(&body, "  call void @ag_trap_if(i1 %%t%u, i32 12)\n",
                       (unsigned)a6);
                a7 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                       (unsigned)a7, p, idx);
                {
                    uint32_t lid = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = load i8, ptr %%t%u, align 1\n",
                           (unsigned)lid, (unsigned)a7);
                    lb_fmt(&body, "  %%t%u = zext i8 %%t%u to i32\n",
                           (unsigned)(lid + 1u), (unsigned)lid);
                    ctx->next_tmp++;
                    (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                                   (unsigned)(lid + 1u));
                }
                slot_store(ctx, base, TID_I32, scratch);
                break;
            }
            case BI_STR_SLICE: {
                char sv[32];
                char p[32];
                char n[32];
                char start[32];
                char count[32];
                char outp[32];
                char outn[32];
                slot_load(ctx, base, TID_STR, sv, sizeof(sv));
                extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
                slot_load(ctx, base + 1u, TID_I64, start, sizeof(start));
                slot_load(ctx, base + 2u, TID_I64, count, sizeof(count));
                lb_fmt(&body,
                       "  call void @rt_str_slice(ptr %s, i32 %s, i64 %s, "
                       "i64 %s, ptr %%sp, ptr %%si32)\n",
                       p, n, start, count);
                load_at(ctx, "%sp", "ptr", outp, sizeof(outp));
                load_at(ctx, "%si32", "i32", outn, sizeof(outn));
                make_str(ctx, outp, outn, scratch, sizeof(scratch));
                slot_store(ctx, base, TID_STR, scratch);
                break;
            }
            case BI_STR_CONCAT: {
                char s1[32];
                char p1[32];
                char n1[32];
                char s2[32];
                char p2[32];
                char n2[32];
                char outp[32];
                char outn[32];
                slot_load(ctx, base, TID_STR, s1, sizeof(s1));
                extract_str(ctx, s1, p1, sizeof(p1), n1, sizeof(n1));
                slot_load(ctx, base + 1u, TID_STR, s2, sizeof(s2));
                extract_str(ctx, s2, p2, sizeof(p2), n2, sizeof(n2));
                lb_fmt(&body,
                       "  call void @rt_str_concat(ptr %s, i32 %s, ptr %s, "
                       "i32 %s, ptr %%sp, ptr %%si32)\n",
                       p1, n1, p2, n2);
                load_at(ctx, "%sp", "ptr", outp, sizeof(outp));
                load_at(ctx, "%si32", "i32", outn, sizeof(outn));
                make_str(ctx, outp, outn, scratch, sizeof(scratch));
                slot_store(ctx, base, TID_STR, scratch);
                break;
            }
            case BI_STR_EQ: {
                char s1[32];
                char s2[32];
                char p1[32];
                char n1[32];
                char p2[32];
                char n2[32];
                uint32_t id;
                slot_load(ctx, base, TID_STR, s1, sizeof(s1));
                extract_str(ctx, s1, p1, sizeof(p1), n1, sizeof(n1));
                slot_load(ctx, base + 1u, TID_STR, s2, sizeof(s2));
                extract_str(ctx, s2, p2, sizeof(p2), n2, sizeof(n2));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_str_eq(ptr %s, i32 %s, ptr %s, "
                       "i32 %s)\n",
                       (unsigned)id, p1, n1, p2, n2);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_ASSERT: {
                char b[32];
                slot_load(ctx, base, TID_BOOL, b, sizeof(b));
                lb_fmt(&body, "  call void @rt_assert(i8 %s)\n", b);
                break;
            }
            case BI_BUF_NEW: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call ptr @rt_buf_new()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BUF, scratch);
                break;
            }
            case BI_BUF_RESERVE: {
                char b[32];
                char c[32];
                slot_load(ctx, base, TID_BUF, b, sizeof(b));
                slot_load(ctx, base + 1u, TID_I64, c, sizeof(c));
                lb_fmt(&body,
                       "  call void @rt_buf_reserve(ptr %s, i64 %s)\n", b, c);
                break;
            }
            case BI_BUF_FREE: {
                char b[32];
                slot_load(ctx, base, TID_BUF, b, sizeof(b));
                lb_fmt(&body, "  call void @%s(ptr %s)\n",
                       ins.imm != 0 ? "rt_buf_release" : "rt_buf_free", b);
                slot_store(ctx, base, TID_BUF, "null");
                break;
            }
            case BI_SLOT_LOAD:
            case BI_SLOT_STORE:
            case BI_SLOT_GET_OPT:
            case BI_SLOT_TRY_PUSH:
                *err = "slot intrinsics must be lowered to slot ops";
                goto fail;
            case BI_SLICE_LEN:
                *err = "slice_len builtin must be lowered to slice_len opcode";
                goto fail;
            case BI_FS_READ_FILE: {
                char path[32];
                char pp[32];
                char pn[32];
                char dst[32];
                char outp[32];
                char outn[32];
                char sv[32];
                uint32_t okid = ctx->next_tmp++;
                uint32_t cid = ctx->next_tmp++;
                slot_load(ctx, base, TID_STR, path, sizeof(path));
                extract_str(ctx, path, pp, sizeof(pp), pn, sizeof(pn));
                slot_load_raw(ctx, base + 1u, "ptr", dst, sizeof(dst));
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_fs_read_file(ptr %s, i32 %s, "
                       "ptr %%sp, ptr %%si32)\n",
                       (unsigned)okid, pp, pn);
                lb_fmt(&body, "  %%t%u = icmp ne i8 %%t%u, 0\n",
                       (unsigned)cid, (unsigned)okid);
                lb_fmt(&body,
                       "  br i1 %%t%u, label %%I%u_fsok, label %%I%u_fsdone\n",
                       (unsigned)cid, (unsigned)pc, (unsigned)pc);
                lb_fmt(&body, "I%u_fsok:\n", (unsigned)pc);
                load_at(ctx, "%sp", "ptr", outp, sizeof(outp));
                load_at(ctx, "%si32", "i32", outn, sizeof(outn));
                make_str(ctx, outp, outn, sv, sizeof(sv));
                store_at(ctx, dst, "%ag_str", sv);
                lb_fmt(&body, "  br label %%I%u_fsdone\n", (unsigned)pc);
                lb_fmt(&body, "I%u_fsdone:\n", (unsigned)pc);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)okid);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_FS_WRITE_FILE: {
                char pth[32];
                char dat[32];
                char pp[32];
                char pn[32];
                char dp[32];
                char dn[32];
                uint32_t id;
                slot_load(ctx, base, TID_STR, pth, sizeof(pth));
                extract_str(ctx, pth, pp, sizeof(pp), pn, sizeof(pn));
                slot_load(ctx, base + 1u, TID_STR, dat, sizeof(dat));
                extract_str(ctx, dat, dp, sizeof(dp), dn, sizeof(dn));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_fs_write_file(ptr %s, i32 %s, "
                       "ptr %s, i32 %s)\n",
                       (unsigned)id, pp, pn, dp, dn);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_FS_EXISTS: {
                char pth[32];
                char pp[32];
                char pn[32];
                uint32_t id;
                slot_load(ctx, base, TID_STR, pth, sizeof(pth));
                extract_str(ctx, pth, pp, sizeof(pp), pn, sizeof(pn));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_fs_exists(ptr %s, i32 %s)\n",
                       (unsigned)id, pp, pn);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_ARG_COUNT: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i32 @rt_arg_count()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I32, scratch);
                break;
            }
            case BI_ARG_AT: {
                char idx[32];
                char outp[32];
                char outn[32];
                slot_load(ctx, base, TID_I32, idx, sizeof(idx));
                lb_fmt(&body,
                       "  call void @rt_arg_at(i32 %s, ptr %%sp, ptr %%si32)\n",
                       idx);
                load_at(ctx, "%sp", "ptr", outp, sizeof(outp));
                load_at(ctx, "%si32", "i32", outn, sizeof(outn));
                make_str(ctx, outp, outn, scratch, sizeof(scratch));
                slot_store(ctx, base, TID_STR, scratch);
                break;
            }
            case BI_CLOCK_NOW_MS: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i64 @rt_clock_now_ms()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_TIMER_AFTER: {
                char v[32];
                uint32_t id;
                slot_load(ctx, base, TID_I64, v, sizeof(v));
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i64 @rt_timer_after(i64 %s)\n",
                       (unsigned)id, v);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_TIMER_EXPIRED: {
                char v[32];
                uint32_t id;
                slot_load(ctx, base, TID_I64, v, sizeof(v));
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i8 @rt_timer_expired(i64 %s)\n",
                       (unsigned)id, v);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_TIMER_REMAINING_MS: {
                char v[32];
                uint32_t id;
                slot_load(ctx, base, TID_I64, v, sizeof(v));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_timer_remaining_ms(i64 %s)\n",
                       (unsigned)id, v);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_TIMER_WAIT: {
                char v[32];
                uint32_t id;
                slot_load(ctx, base, TID_I64, v, sizeof(v));
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i8 @rt_timer_wait(i64 %s)\n",
                       (unsigned)id, v);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_TASK_AWAIT_TIMEOUT: {
                char outer[32];
                char inner[32];
                char ms[32];
                uint32_t id;
                slot_load(ctx, base, TID_THREAD, outer, sizeof(outer));
                load_at(ctx, outer, "ptr", inner, sizeof(inner));
                slot_load(ctx, base + 1u, TID_I64, ms, sizeof(ms));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_task_await_timeout(ptr %s, "
                       "i64 %s)\n",
                       (unsigned)id, inner, ms);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_RAW_ALLOC: {
                char sz[32];
                uint32_t id;
                slot_load(ctx, base, TID_I64, sz, sizeof(sz));
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call ptr @rt_raw_alloc(i64 %s)\n",
                       (unsigned)id, sz);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, h, scratch);
                break;
            }
            case BI_RAW_FREE: {
                char p[32];
                slot_load(ctx, base, h, p, sizeof(p));
                lb_fmt(&body, "  call void @rt_raw_free(ptr %s)\n", p);
                break;
            }
            case BI_PTR_ADDR: {
                char p[32];
                uint32_t id;
                slot_load(ctx, base, h, p, sizeof(p));
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i64 @rt_ptr_addr(ptr %s)\n",
                       (unsigned)id, p);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_U64, scratch);
                break;
            }
            case BI_PTR_FROM_ADDR: {
                char a[32];
                uint32_t id;
                slot_load(ctx, base, TID_U64, a, sizeof(a));
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call ptr @rt_ptr_from_addr(i64 %s)\n",
                       (unsigned)id, a);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, h, scratch);
                break;
            }
            case BI_PTR_ATOMIC_LOAD: {
                char p[32];
                uint32_t id;
                slot_load(ctx, base, h, p, sizeof(p));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_ptr_atomic_load(ptr %s)\n",
                       (unsigned)id, p);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_PTR_ATOMIC_STORE: {
                char p[32];
                char v[32];
                slot_load(ctx, base, h, p, sizeof(p));
                slot_load(ctx, base + 1u, TID_I64, v, sizeof(v));
                lb_fmt(&body,
                       "  call void @rt_ptr_atomic_store(ptr %s, i64 %s)\n",
                       p, v);
                break;
            }
            case BI_PTR_ATOMIC_CAS: {
                char p[32];
                char e[32];
                char dval[32];
                uint32_t id;
                slot_load(ctx, base, h, p, sizeof(p));
                slot_load(ctx, base + 1u, TID_I64, e, sizeof(e));
                slot_load(ctx, base + 2u, TID_I64, dval, sizeof(dval));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_ptr_atomic_cas(ptr %s, i64 %s, "
                       "i64 %s)\n",
                       (unsigned)id, p, e, dval);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_PTR_ATOMIC_ADD: {
                char p[32];
                char dval[32];
                uint32_t id;
                slot_load(ctx, base, h, p, sizeof(p));
                slot_load(ctx, base + 1u, TID_I64, dval, sizeof(dval));
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i64 @rt_ptr_atomic_add(ptr %s, i64 %s)\n",
                       (unsigned)id, p, dval);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_THREAD_ALLOC_SETUP:
                lb_str(&body, "  call void @rt_thread_allocator_enable()\n");
                break;
            case BI_THREAD_ALLOC_RESET:
                lb_str(&body, "  call void @rt_thread_allocator_reset()\n");
                break;
            case BI_THREAD_ALLOC_ACTIVE: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call i8 @rt_thread_allocator_active()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_BOOL, scratch);
                break;
            }
            case BI_THREAD_ALLOC_COUNT: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i64 @rt_thread_alloc_count()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_THREAD_ALLOC_BYTES: {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call i64 @rt_thread_alloc_bytes()\n",
                       (unsigned)id);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)id);
                slot_store(ctx, base, TID_I64, scratch);
                break;
            }
            case BI_COUNT:
            default:
                *err = "unknown builtin while emitting LLVM IR";
                goto fail;
            }
            (void)rty;
            break;
        }
        case BC_STRUCT_NEW: {
            const BcTypeDef *td = &mod->types[ins.operand];
            uint32_t base = (uint32_t)(d - (int32_t)td->nfields);
            uint32_t f;
            char (*vals)[32];
            vals = (char (*)[32])calloc(td->nfields == 0 ? 1u : td->nfields,
                                        sizeof(*vals));
            if (vals == NULL) {
                *err = "out of memory emitting struct literal";
                goto fail;
            }
            for (f = 0; f < td->nfields; f++) {
                TypeId ft = td->field_types[f];
                slot_load(ctx, base + f, ft, vals[f], sizeof(vals[f]));
            }
            if (ctx->recursive[ins.operand]) {
                TypeLayout blayout;
                char bptr[32];
                uint32_t id;
                if (!layout_aggregate_body(mod, (TypeId)ins.operand,
                                           &blayout)) {
                    free(vals);
                    *err = "invalid recursive struct body layout";
                    goto fail;
                }
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call ptr @rt_box_alloc_owned(i64 %u)\n",
                       (unsigned)id, (unsigned)blayout.size);
                (void)snprintf(bptr, sizeof(bptr), "%%t%u", (unsigned)id);
                slot_store_raw(ctx, base, "ptr", bptr);
                for (f = 0; f < td->nfields; f++) {
                    uint32_t off = 0;
                    char addr[32];
                    char ftn[48];
                    if (!layout_struct_field(mod, (TypeId)ins.operand, f,
                                             &off, NULL)) {
                        free(vals);
                        *err = "invalid struct field layout";
                        goto fail;
                    }
                    emit_gep_offset(ctx, bptr, off, addr, sizeof(addr));
                    (void)llvm_value_type(ctx, td->field_types[f], ftn,
                                          sizeof(ftn));
                    store_at(ctx, addr, ftn, vals[f]);
                }
            } else {
                char sp[32];
                char ty[48];
                char zl[32];
                slot_ptr(ctx, base, sp, sizeof(sp));
                (void)llvm_value_type(ctx, (TypeId)ins.operand, ty, sizeof(ty));
                zero_literal(ty, zl, sizeof(zl));
                store_at(ctx, sp, ty, zl);
                for (f = 0; f < td->nfields; f++) {
                    uint32_t off = 0;
                    char addr[32];
                    char ftn[48];
                    if (!layout_struct_field(mod, (TypeId)ins.operand, f,
                                             &off, NULL)) {
                        free(vals);
                        *err = "invalid struct field layout";
                        goto fail;
                    }
                    emit_gep_offset(ctx, sp, off, addr, sizeof(addr));
                    (void)llvm_value_type(ctx, td->field_types[f], ftn,
                                          sizeof(ftn));
                    store_at(ctx, addr, ftn, vals[f]);
                }
            }
            free(vals);
            break;
        }
        case BC_ENUM_NEW: {
            const BcTypeDef *td = &mod->types[ins.operand];
            uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
            uint32_t nargs = (uint32_t)(ins.imm >> 32);
            const BcVariantDef *vd = &td->variants[variant];
            uint32_t base = (uint32_t)(d - (int32_t)nargs);
            uint32_t f;
            char (*vals)[32];
            vals = (char (*)[32])calloc(nargs == 0 ? 1u : nargs,
                                        sizeof(*vals));
            if (vals == NULL) {
                *err = "out of memory emitting enum literal";
                goto fail;
            }
            for (f = 0; f < nargs; f++) {
                slot_load(ctx, base + f, vd->field_types[f], vals[f],
                          sizeof(vals[f]));
            }
            if (ctx->recursive[ins.operand]) {
                TypeLayout blayout;
                char bptr[32];
                char tagp[32];
                uint32_t id;
                if (!layout_aggregate_body(mod, (TypeId)ins.operand,
                                           &blayout)) {
                    free(vals);
                    *err = "invalid recursive enum body layout";
                    goto fail;
                }
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = call ptr @rt_box_alloc_owned(i64 %u)\n",
                       (unsigned)id, (unsigned)blayout.size);
                (void)snprintf(bptr, sizeof(bptr), "%%t%u", (unsigned)id);
                slot_store_raw(ctx, base, "ptr", bptr);
                emit_gep_offset(ctx, bptr, 0, tagp, sizeof(tagp));
                (void)snprintf(scratch, sizeof(scratch), "%u",
                               (unsigned)variant);
                store_at(ctx, tagp, "i32", scratch);
                for (f = 0; f < nargs; f++) {
                    uint32_t off = 0;
                    char addr[32];
                    char ftn[48];
                    if (!variant_field_offset(mod, (TypeId)ins.operand,
                                              variant, f, &off, NULL)) {
                        free(vals);
                        *err = "invalid enum payload layout";
                        goto fail;
                    }
                    emit_gep_offset(ctx, bptr, off, addr, sizeof(addr));
                    (void)llvm_value_type(ctx, vd->field_types[f], ftn,
                                          sizeof(ftn));
                    store_at(ctx, addr, ftn, vals[f]);
                }
            } else {
                char sp[32];
                char ty[48];
                char zl[32];
                slot_ptr(ctx, base, sp, sizeof(sp));
                (void)llvm_value_type(ctx, (TypeId)ins.operand, ty, sizeof(ty));
                zero_literal(ty, zl, sizeof(zl));
                store_at(ctx, sp, ty, zl);
                (void)snprintf(scratch, sizeof(scratch), "%u",
                               (unsigned)variant);
                store_at(ctx, sp, "i32", scratch);
                for (f = 0; f < nargs; f++) {
                    uint32_t off = 0;
                    char addr[32];
                    char ftn[48];
                    if (!variant_field_offset(mod, (TypeId)ins.operand,
                                              variant, f, &off, NULL)) {
                        free(vals);
                        *err = "invalid enum payload layout";
                        goto fail;
                    }
                    emit_gep_offset(ctx, sp, off, addr, sizeof(addr));
                    (void)llvm_value_type(ctx, vd->field_types[f], ftn,
                                          sizeof(ftn));
                    store_at(ctx, addr, ftn, vals[f]);
                }
            }
            free(vals);
            break;
        }
        case BC_FIELD_GET: {
            const BcTypeDef *td = &mod->types[ins.operand];
            TypeId ft = td->field_types[ins.imm];
            uint32_t off = 0;
            char agg[32];
            char addr[32];
            char ftn[48];
            char val[32];
            if (!layout_struct_field(mod, (TypeId)ins.operand,
                                     (uint32_t)ins.imm, &off, NULL)) {
                *err = "invalid struct field layout";
                goto fail;
            }
            if (ctx->recursive[ins.operand]) {
                char sp[32];
                slot_ptr(ctx, (uint32_t)(d - 1), sp, sizeof(sp));
                load_at(ctx, sp, "ptr", agg, sizeof(agg));
            } else {
                slot_ptr(ctx, (uint32_t)(d - 1), agg, sizeof(agg));
            }
            emit_gep_offset(ctx, agg, off, addr, sizeof(addr));
            (void)llvm_value_type(ctx, ft, ftn, sizeof(ftn));
            load_at(ctx, addr, ftn, val, sizeof(val));
            slot_store(ctx, (uint32_t)(d - 1), ft, val);
            break;
        }
        case BC_FIELD_SET: {
            const BcTypeDef *td = &mod->types[ins.operand];
            TypeId ft = td->field_types[ins.imm];
            uint32_t off = 0;
            char agg[32];
            char addr[32];
            char ftn[48];
            char val[32];
            if (!layout_struct_field(mod, (TypeId)ins.operand,
                                     (uint32_t)ins.imm, &off, NULL)) {
                *err = "invalid struct field layout";
                goto fail;
            }
            if (ctx->recursive[ins.operand]) {
                char sp[32];
                slot_ptr(ctx, (uint32_t)(d - 2), sp, sizeof(sp));
                load_at(ctx, sp, "ptr", agg, sizeof(agg));
            } else {
                slot_ptr(ctx, (uint32_t)(d - 2), agg, sizeof(agg));
            }
            emit_gep_offset(ctx, agg, off, addr, sizeof(addr));
            (void)llvm_value_type(ctx, ft, ftn, sizeof(ftn));
            slot_load(ctx, (uint32_t)(d - 1), ft, val, sizeof(val));
            store_at(ctx, addr, ftn, val);
            break;
        }
        case BC_FIELD_SET_LOCAL: {
            const BcTypeDef *td = &mod->types[ins.operand];
            uint32_t field = (uint32_t)(ins.imm >> 32);
            uint32_t lslot = (uint32_t)(ins.imm & UINT32_MAX);
            TypeId ft = td->field_types[field];
            uint32_t off = 0;
            char lp[32];
            char agg[32];
            char addr[32];
            char ftn[48];
            char val[32];
            if (!layout_struct_field(mod, (TypeId)ins.operand, field, &off,
                                     NULL)) {
                *err = "invalid struct field layout";
                goto fail;
            }
            local_ptr_name(lslot, lp, sizeof(lp));
            if (ctx->recursive[ins.operand]) {
                load_at(ctx, lp, "ptr", agg, sizeof(agg));
            } else {
                (void)snprintf(agg, sizeof(agg), "%s", lp);
            }
            emit_gep_offset(ctx, agg, off, addr, sizeof(addr));
            (void)llvm_value_type(ctx, ft, ftn, sizeof(ftn));
            slot_load(ctx, (uint32_t)(d - 1), ft, val, sizeof(val));
            store_at(ctx, addr, ftn, val);
            break;
        }
        case BC_FIELD_SET_REF: {
            const BcTypeDef *td = &mod->types[ins.operand];
            TypeId ft = td->field_types[ins.imm];
            uint32_t off = 0;
            char ref[32];
            char agg[32];
            char addr[32];
            char ftn[48];
            char val[32];
            if (!layout_struct_field(mod, (TypeId)ins.operand,
                                     (uint32_t)ins.imm, &off, NULL)) {
                *err = "invalid struct field layout";
                goto fail;
            }
            slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", ref, sizeof(ref));
            if (ctx->recursive[ins.operand]) {
                load_at(ctx, ref, "ptr", agg, sizeof(agg));
            } else {
                (void)snprintf(agg, sizeof(agg), "%s", ref);
            }
            emit_gep_offset(ctx, agg, off, addr, sizeof(addr));
            (void)llvm_value_type(ctx, ft, ftn, sizeof(ftn));
            slot_load(ctx, (uint32_t)(d - 1), ft, val, sizeof(val));
            store_at(ctx, addr, ftn, val);
            break;
        }
        case BC_ENUM_TAG: {
            char agg[32];
            char addr[32];
            char val[32];
            if (ctx->recursive[ins.operand]) {
                char sp[32];
                slot_ptr(ctx, (uint32_t)(d - 1), sp, sizeof(sp));
                load_at(ctx, sp, "ptr", agg, sizeof(agg));
            } else {
                slot_ptr(ctx, (uint32_t)(d - 1), agg, sizeof(agg));
            }
            emit_gep_offset(ctx, agg, 0, addr, sizeof(addr));
            load_at(ctx, addr, "i32", val, sizeof(val));
            slot_store(ctx, (uint32_t)(d - 1), TID_U32, val);
            break;
        }
        case BC_ENUM_PAYLOAD: {
            const BcTypeDef *td = &mod->types[ins.operand];
            uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
            uint32_t field = (uint32_t)(ins.imm >> 32);
            TypeId pt = td->variants[variant].field_types[field];
            uint32_t off = 0;
            char agg[32];
            char addr[32];
            char ptn[48];
            char val[32];
            if (!variant_field_offset(mod, (TypeId)ins.operand, variant,
                                      field, &off, NULL)) {
                *err = "invalid enum payload layout";
                goto fail;
            }
            if (ctx->recursive[ins.operand]) {
                char sp[32];
                slot_ptr(ctx, (uint32_t)(d - 1), sp, sizeof(sp));
                load_at(ctx, sp, "ptr", agg, sizeof(agg));
            } else {
                slot_ptr(ctx, (uint32_t)(d - 1), agg, sizeof(agg));
            }
            emit_gep_offset(ctx, agg, off, addr, sizeof(addr));
            (void)llvm_value_type(ctx, pt, ptn, sizeof(ptn));
            load_at(ctx, addr, ptn, val, sizeof(val));
            slot_store(ctx, (uint32_t)(d - 1), pt, val);
            break;
        }
        case BC_EQ_STR:
        case BC_NE_STR: {
            char s1[32];
            char s2[32];
            char p1[32];
            char n1[32];
            char p2[32];
            char n2[32];
            uint32_t eid = ctx->next_tmp++;
            slot_load(ctx, (uint32_t)(d - 2), TID_STR, s1, sizeof(s1));
            extract_str(ctx, s1, p1, sizeof(p1), n1, sizeof(n1));
            slot_load(ctx, (uint32_t)(d - 1), TID_STR, s2, sizeof(s2));
            extract_str(ctx, s2, p2, sizeof(p2), n2, sizeof(n2));
            lb_fmt(&body,
                   "  %%t%u = call i8 @rt_str_eq(ptr %s, i32 %s, ptr %s, "
                   "i32 %s)\n",
                   (unsigned)eid, p1, n1, p2, n2);
            if (op == BC_NE_STR) {
                uint32_t cid = ctx->next_tmp++;
                uint32_t zid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp eq i8 %%t%u, 0\n",
                       (unsigned)cid, (unsigned)eid);
                lb_fmt(&body, "  %%t%u = zext i1 %%t%u to i8\n",
                       (unsigned)zid, (unsigned)cid);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)zid);
            } else {
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)eid);
            }
            slot_store(ctx, (uint32_t)(d - 2), TID_BOOL, scratch);
            break;
        }
        case BC_LT_STR: case BC_LE_STR: case BC_GT_STR: case BC_GE_STR: {
            char s1[32];
            char s2[32];
            char p1[32];
            char n1[32];
            char p2[32];
            char n2[32];
            uint32_t cid = ctx->next_tmp++;
            uint32_t cmpid = ctx->next_tmp++;
            uint32_t zid = ctx->next_tmp++;
            const char *pred = op == BC_LT_STR ? "slt"
                             : op == BC_LE_STR ? "sle"
                             : op == BC_GT_STR ? "sgt" : "sge";
            slot_load(ctx, (uint32_t)(d - 2), TID_STR, s1, sizeof(s1));
            extract_str(ctx, s1, p1, sizeof(p1), n1, sizeof(n1));
            slot_load(ctx, (uint32_t)(d - 1), TID_STR, s2, sizeof(s2));
            extract_str(ctx, s2, p2, sizeof(p2), n2, sizeof(n2));
            lb_fmt(&body,
                   "  %%t%u = call i32 @rt_str_cmp(ptr %s, i32 %s, ptr %s, "
                   "i32 %s)\n",
                   (unsigned)cmpid, p1, n1, p2, n2);
            lb_fmt(&body, "  %%t%u = icmp %s i32 %%t%u, 0\n",
                   (unsigned)cid, pred, (unsigned)cmpid);
            lb_fmt(&body, "  %%t%u = zext i1 %%t%u to i8\n", (unsigned)zid,
                   (unsigned)cid);
            (void)snprintf(scratch, sizeof(scratch), "%%t%u", (unsigned)zid);
            slot_store(ctx, (uint32_t)(d - 2), TID_BOOL, scratch);
            break;
        }
        case BC_ARRAY_NEW: {
            const BcTypeDef *td = &mod->types[ins.operand];
            uint32_t base = (uint32_t)(d - (int32_t)td->array_len);
            uint32_t k;
            TypeLayout el;
            char (*vals)[32];
            char sp[32];
            char ty[48];
            char zl[32];
            (void)layout_type(mod, td->base, &el);
            vals = (char (*)[32])calloc(td->array_len == 0 ? 1u
                                                            : td->array_len,
                                        sizeof(*vals));
            if (vals == NULL) {
                *err = "out of memory emitting array literal";
                goto fail;
            }
            for (k = 0; k < td->array_len; k++) {
                slot_load(ctx, base + k, td->base, vals[k], sizeof(vals[k]));
            }
            slot_ptr(ctx, base, sp, sizeof(sp));
            (void)llvm_value_type(ctx, (TypeId)ins.operand, ty, sizeof(ty));
            zero_literal(ty, zl, sizeof(zl));
            store_at(ctx, sp, ty, zl);
            for (k = 0; k < td->array_len; k++) {
                char addr[32];
                char et[48];
                emit_gep_offset(ctx, sp, (uint64_t)k * el.size, addr,
                                sizeof(addr));
                (void)llvm_value_type(ctx, td->base, et, sizeof(et));
                store_at(ctx, addr, et, vals[k]);
            }
            free(vals);
            break;
        }
        case BC_ARRAY_GET:
        case BC_ARRAY_GET_NC: {
            const BcTypeDef *td = &mod->types[ins.operand];
            TypeLayout el;
            char idx[32];
            char sp[32];
            char bad1[32];
            char bad2[32];
            char bad[32];
            char offid[32];
            char addr[32];
            char et[48];
            char val[32];
            uint32_t id;
            (void)layout_type(mod, td->base, &el);
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, idx, sizeof(idx));
            if (op == BC_ARRAY_GET) {
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)id,
                       idx);
                (void)snprintf(bad1, sizeof(bad1), "%%t%u", (unsigned)id);
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = icmp uge i64 %s, %u\n", (unsigned)id, idx,
                       (unsigned)td->array_len);
                (void)snprintf(bad2, sizeof(bad2), "%%t%u", (unsigned)id);
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad1,
                       bad2);
                (void)snprintf(bad, sizeof(bad), "%%t%u", (unsigned)id);
                lb_fmt(&body,
                       "  call void @ag_trap_if(i1 %s, i32 11)\n", bad);
            }
            slot_ptr(ctx, (uint32_t)(d - 2), sp, sizeof(sp));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)el.size);
            (void)snprintf(offid, sizeof(offid), "%%t%u", (unsigned)id);
            emit_gep_offset(ctx, sp, 0, addr, sizeof(addr));
            {
                uint32_t gid = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                       (unsigned)gid, sp, offid);
                (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)gid);
            }
            (void)llvm_value_type(ctx, td->base, et, sizeof(et));
            load_at(ctx, addr, et, val, sizeof(val));
            slot_store(ctx, (uint32_t)(d - 2), td->base, val);
            break;
        }
        case BC_STR_GET: {
            char sv[32];
            char p[32];
            char n[32];
            char idx[32];
            char bad1[32];
            char bad2[32];
            char bad3[32];
            char bad4[32];
            char bad[32];
            char n64[32];
            char addr[32];
            char bv[32];
            uint32_t id;
            slot_load(ctx, (uint32_t)(d - 2), TID_STR, sv, sizeof(sv));
            extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, idx, sizeof(idx));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)id, idx);
            (void)snprintf(bad1, sizeof(bad1), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = and i32 %s, 2147483647\n", (unsigned)id, n);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = zext i32 %%t%u to i64\n", (unsigned)id,
                   (unsigned)(id - 1u));
            (void)snprintf(n64, sizeof(n64), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp uge i64 %s, %s\n", (unsigned)id,
                   idx, n64);
            (void)snprintf(bad2, sizeof(bad2), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp eq ptr %s, null\n", (unsigned)id, p);
            (void)snprintf(bad3, sizeof(bad3), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad1,
                   bad2);
            (void)snprintf(bad4, sizeof(bad4), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad4,
                   bad3);
            (void)snprintf(bad, sizeof(bad), "%%t%u", (unsigned)id);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %s, i32 12)\n", bad);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                   (unsigned)id, p, idx);
            (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)id);
            load_at(ctx, addr, "i8", bv, sizeof(bv));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = zext i8 %s to i32\n", (unsigned)id, bv);
            (void)snprintf(scratch, sizeof(scratch), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 2), TID_I32, scratch);
            break;
        }
        case BC_STR_FROM: {
            TypeId src = (TypeId)ins.operand;
            char val[32];
            char outp[32];
            char outn[32];
            const char *cfn = NULL;
            const char *ty = NULL;
            if (src == TID_STR) {
                char sv[32];
                char p[32];
                char n[32];
                slot_load(ctx, (uint32_t)(d - 1), TID_STR, sv, sizeof(sv));
                extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
                lb_fmt(&body,
                       "  call void @rt_str_fmt_str(ptr %s, i32 %s, "
                       "i64 %" PRId64 ", ptr %%sp, ptr %%si32)\n",
                       p, n, (int64_t)ins.imm);
            } else {
                if (ins.imm == 0) {
                    switch ((TypeKind)mod->types[src].kind) {
                    case TY_BOOL: cfn = "rt_str_from_bool"; ty = "i8"; break;
                    case TY_I32: cfn = "rt_str_from_i32"; ty = "i32"; break;
                    case TY_I64: cfn = "rt_str_from_i64"; ty = "i64"; break;
                    case TY_U32: cfn = "rt_str_from_u32"; ty = "i32"; break;
                    case TY_U64: cfn = "rt_str_from_u64"; ty = "i64"; break;
                    case TY_F32: cfn = "rt_str_from_f32"; ty = "float"; break;
                    case TY_F64: cfn = "rt_str_from_f64"; ty = "double"; break;
                    default: break;
                    }
                    if (cfn == NULL) {
                        *err = "invalid str_from source type";
                        goto fail;
                    }
                    slot_load(ctx, (uint32_t)(d - 1), src, val, sizeof(val));
                    lb_fmt(&body,
                           "  call void @%s(%s %s, ptr %%sp, ptr %%si32)\n",
                           cfn, ty, val);
                } else {
                    switch ((TypeKind)mod->types[src].kind) {
                    case TY_BOOL: cfn = "rt_str_fmt_bool"; ty = "i8"; break;
                    case TY_I32: cfn = "rt_str_fmt_i32"; ty = "i32"; break;
                    case TY_I64: cfn = "rt_str_fmt_i64"; ty = "i64"; break;
                    case TY_U32: cfn = "rt_str_fmt_u32"; ty = "i32"; break;
                    case TY_U64: cfn = "rt_str_fmt_u64"; ty = "i64"; break;
                    case TY_F32: cfn = "rt_str_fmt_f32"; ty = "float"; break;
                    case TY_F64: cfn = "rt_str_fmt_f64"; ty = "double"; break;
                    default: break;
                    }
                    if (cfn == NULL) {
                        *err = "invalid str_from source type";
                        goto fail;
                    }
                    slot_load(ctx, (uint32_t)(d - 1), src, val, sizeof(val));
                    lb_fmt(&body,
                           "  call void @%s(%s %s, i64 %" PRId64 ", "
                           "ptr %%sp, ptr %%si32)\n",
                           cfn, ty, val, (int64_t)ins.imm);
                }
            }
            load_at(ctx, "%sp", "ptr", outp, sizeof(outp));
            load_at(ctx, "%si32", "i32", outn, sizeof(outn));
            make_str(ctx, outp, outn, scratch, sizeof(scratch));
            slot_store(ctx, (uint32_t)(d - 1), TID_STR, scratch);
            break;
        }
        case BC_ARRAY_SET_LOCAL:
        case BC_ARRAY_SET_LOCAL_NC: {
            const BcTypeDef *td = &mod->types[ins.operand];
            TypeLayout el;
            char idx[32];
            char lp[32];
            char val[32];
            char offid[32];
            char addr[32];
            char et[48];
            uint32_t id;
            (void)layout_type(mod, td->base, &el);
            slot_load(ctx, (uint32_t)(d - 2), TID_I64, idx, sizeof(idx));
            if (op == BC_ARRAY_SET_LOCAL) {
                char bad1[32];
                char bad2[32];
                char bad[32];
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)id,
                       idx);
                (void)snprintf(bad1, sizeof(bad1), "%%t%u", (unsigned)id);
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = icmp uge i64 %s, %u\n", (unsigned)id, idx,
                       (unsigned)td->array_len);
                (void)snprintf(bad2, sizeof(bad2), "%%t%u", (unsigned)id);
                id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad1,
                       bad2);
                (void)snprintf(bad, sizeof(bad), "%%t%u", (unsigned)id);
                lb_fmt(&body, "  call void @ag_trap_if(i1 %s, i32 11)\n", bad);
            }
            local_ptr_name((uint32_t)ins.imm, lp, sizeof(lp));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)el.size);
            (void)snprintf(offid, sizeof(offid), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                   (unsigned)id, lp, offid);
            (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)id);
            (void)llvm_value_type(ctx, td->base, et, sizeof(et));
            slot_load(ctx, (uint32_t)(d - 1), td->base, val, sizeof(val));
            store_at(ctx, addr, et, val);
            break;
        }
        case BC_SLOT_LOAD: {
            TypeId st = (TypeId)ins.operand;
            TypeLayout tl;
            uint32_t base = (uint32_t)(d - 2);
            char buf[32];
            char idx[32];
            char dst[32];
            if (!layout_type(mod, st, &tl)) {
                *err = "invalid slot type layout";
                goto fail;
            }
            slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", buf, sizeof(buf));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, idx, sizeof(idx));
            slot_ptr(ctx, base, dst, sizeof(dst));
            lb_fmt(&body,
                   "  call void @rt_buf_get(ptr %s, i64 %s, ptr %s, i64 %u)\n",
                   buf, idx, dst, (unsigned)tl.size);
            break;
        }
        case BC_SLOT_RESERVE: {
            TypeLayout tl;
            char buf[32];
            char cap[32];
            if (!layout_type(mod, (TypeId)ins.operand, &tl)) {
                *err = "invalid slot type layout";
                goto fail;
            }
            slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", buf, sizeof(buf));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, cap, sizeof(cap));
            lb_fmt(&body,
                   "  call void @rt_buf_reserve_sized(ptr %s, i64 %s, i64 %u)\n",
                   buf, cap, (unsigned)tl.size);
            break;
        }
        case BC_SLOT_REF: {
            TypeLayout tl;
            char buf[32];
            char idx[32];
            char slots[32];
            char cap[32];
            char addr[32];
            uint32_t id;
            if (!layout_type(mod, (TypeId)ins.operand, &tl)) {
                *err = "invalid slot type layout";
                goto fail;
            }
            slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", buf, sizeof(buf));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, idx, sizeof(idx));
            lb_fmt(&body,
                   "  call void @ag_buf_info(ptr %s, ptr %%sp, ptr %%si64)\n",
                   buf);
            load_at(ctx, "%sp", "ptr", slots, sizeof(slots));
            load_at(ctx, "%si64", "i64", cap, sizeof(cap));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp uge i64 %s, %s\n", (unsigned)id,
                   idx, cap);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %%t%u, i32 11)\n",
                   (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)tl.size);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %%t%u\n",
                   (unsigned)id, slots, (unsigned)(id - 1u));
            (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)id);
            slot_store_raw(ctx, (uint32_t)(d - 2), "ptr", addr);
            break;
        }
        case BC_FIELD_REF: {
            uint32_t off = 0;
            char ref[32];
            char agg[32];
            char addr[32];
            if (!layout_struct_field(mod, (TypeId)ins.operand,
                                     (uint32_t)(ins.imm >> 32), &off, NULL)) {
                *err = "invalid struct field layout";
                goto fail;
            }
            slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", ref, sizeof(ref));
            if (ctx->recursive[ins.operand]) {
                load_at(ctx, ref, "ptr", agg, sizeof(agg));
            } else {
                (void)snprintf(agg, sizeof(agg), "%s", ref);
            }
            emit_gep_offset(ctx, agg, off, addr, sizeof(addr));
            slot_store_raw(ctx, (uint32_t)(d - 1), "ptr", addr);
            break;
        }
        case BC_SLOT_STORE: {
            TypeId st = (TypeId)ins.operand;
            TypeLayout tl;
            char buf[32];
            char idx[32];
            char src[32];
            if (!layout_type(mod, st, &tl)) {
                *err = "invalid slot type layout";
                goto fail;
            }
            slot_load_raw(ctx, (uint32_t)(d - 3), "ptr", buf, sizeof(buf));
            slot_load(ctx, (uint32_t)(d - 2), TID_I64, idx, sizeof(idx));
            slot_ptr(ctx, (uint32_t)(d - 1), src, sizeof(src));
            lb_fmt(&body,
                   "  call void @rt_buf_set(ptr %s, i64 %s, ptr %s, i64 %u)\n",
                   buf, idx, src, (unsigned)tl.size);
            break;
        }
        case BC_SLOT_TRY_PUSH: {
            TypeId st = (TypeId)ins.operand;
            TypeLayout tl;
            uint32_t base = (uint32_t)(d - 4);
            char buf[32];
            char idx[32];
            char cnt[32];
            char slots[32];
            char cap[32];
            char lim[32];
            char cond[32];
            char val[32];
            char stn[48];
            char offid[32];
            char addr[32];
            char newr[32];
            uint32_t id;
            if (!layout_type(mod, st, &tl)) {
                *err = "invalid slot type layout";
                goto fail;
            }
            slot_load_raw(ctx, base, "ptr", buf, sizeof(buf));
            slot_load(ctx, base + 1u, TID_I64, idx, sizeof(idx));
            slot_load(ctx, base + 2u, TID_I64, cnt, sizeof(cnt));
            lb_fmt(&body,
                   "  call void @ag_buf_info(ptr %s, ptr %%sp, ptr %%si64)\n",
                   buf);
            load_at(ctx, "%sp", "ptr", slots, sizeof(slots));
            load_at(ctx, "%si64", "i64", cap, sizeof(cap));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp sgt i64 %s, 0\n", (unsigned)id, cnt);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = select i1 %%t%u, i64 %s, i64 0\n",
                   (unsigned)id, (unsigned)(id - 1u), cnt);
            (void)snprintf(lim, sizeof(lim), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp ugt i64 %s, %s\n", (unsigned)id, lim,
                   cap);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = select i1 %%t%u, i64 %s, i64 %s\n",
                   (unsigned)id, (unsigned)(id - 1u), cap, lim);
            (void)snprintf(lim, sizeof(lim), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp ult i64 %s, %s\n", (unsigned)id, idx,
                   lim);
            (void)snprintf(cond, sizeof(cond), "%%t%u", (unsigned)id);
            lb_fmt(&body, "  store i64 -1, ptr %%si64, align 1\n");
            lb_fmt(&body,
                   "  br i1 %s, label %%I%u_push_ok, label %%I%u_push_done\n",
                   cond, (unsigned)pc, (unsigned)pc);
            lb_fmt(&body, "I%u_push_ok:\n", (unsigned)pc);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)tl.size);
            (void)snprintf(offid, sizeof(offid), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                   (unsigned)id, slots, offid);
            (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)id);
            (void)llvm_value_type(ctx, st, stn, sizeof(stn));
            slot_load(ctx, base + 3u, st, val, sizeof(val));
            store_at(ctx, addr, stn, val);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = add i64 %s, 1\n", (unsigned)id, idx);
            (void)snprintf(newr, sizeof(newr), "%%t%u", (unsigned)id);
            lb_fmt(&body, "  store i64 %s, ptr %%si64, align 1\n", newr);
            lb_fmt(&body, "  br label %%I%u_push_done\n", (unsigned)pc);
            lb_fmt(&body, "I%u_push_done:\n", (unsigned)pc);
            load_at(ctx, "%si64", "i64", newr, sizeof(newr));
            slot_store(ctx, base, TID_I64, newr);
            break;
        }
        case BC_SLOT_GET_OPT: {
            TypeId st = (TypeId)ins.operand;
            TypeId opt = (TypeId)ins.imm;
            TypeLayout tl;
            uint32_t base = (uint32_t)(d - 3);
            char buf[32];
            char idx[32];
            char len[32];
            char slots[32];
            char cap[32];
            char lim[32];
            char cond[32];
            char ty[48];
            char sp[32];
            char val[32];
            char stn[48];
            char offid[32];
            char payaddr[32];
            char zl[32];
            uint32_t id;
            if (!layout_type(mod, st, &tl)) {
                *err = "invalid slot type layout";
                goto fail;
            }
            slot_load_raw(ctx, base, "ptr", buf, sizeof(buf));
            slot_load(ctx, base + 1u, TID_I64, idx, sizeof(idx));
            slot_load(ctx, base + 2u, TID_I64, len, sizeof(len));
            lb_fmt(&body,
                   "  call void @ag_buf_info(ptr %s, ptr %%sp, ptr %%si64)\n",
                   buf);
            load_at(ctx, "%sp", "ptr", slots, sizeof(slots));
            load_at(ctx, "%si64", "i64", cap, sizeof(cap));
            {
                uint32_t t1 = ctx->next_tmp++;
                uint32_t t2 = ctx->next_tmp++;
                uint32_t t3 = ctx->next_tmp++;
                uint32_t t4 = ctx->next_tmp++;
                uint32_t t5 = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp sgt i64 %s, 0\n", (unsigned)t1,
                       len);
                lb_fmt(&body,
                       "  %%t%u = select i1 %%t%u, i64 %s, i64 0\n",
                       (unsigned)t2, (unsigned)t1, len);
                (void)snprintf(lim, sizeof(lim), "%%t%u", (unsigned)t2);
                lb_fmt(&body,
                       "  %%t%u = icmp ugt i64 %s, %s\n", (unsigned)t3, lim,
                       cap);
                lb_fmt(&body,
                       "  %%t%u = select i1 %%t%u, i64 %s, i64 %s\n",
                       (unsigned)t4, (unsigned)t3, cap, lim);
                (void)snprintf(lim, sizeof(lim), "%%t%u", (unsigned)t4);
                lb_fmt(&body,
                       "  %%t%u = icmp ult i64 %s, %s\n", (unsigned)t5, idx,
                       lim);
                (void)snprintf(cond, sizeof(cond), "%%t%u", (unsigned)t5);
                id = t5;
            }
            slot_ptr(ctx, base, sp, sizeof(sp));
            (void)llvm_value_type(ctx, opt, ty, sizeof(ty));
            zero_literal(ty, zl, sizeof(zl));
            store_at(ctx, sp, ty, zl);
            lb_fmt(&body,
                   "  br i1 %s, label %%I%u_opt_hit, label %%I%u_opt_done\n",
                   cond, (unsigned)pc, (unsigned)pc);
            lb_fmt(&body, "I%u_opt_hit:\n", (unsigned)pc);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)tl.size);
            (void)snprintf(offid, sizeof(offid), "%%t%u", (unsigned)id);
            {
                char tmpaddr[32];
                uint32_t gid = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                       (unsigned)gid, slots, offid);
                (void)snprintf(tmpaddr, sizeof(tmpaddr), "%%t%u",
                               (unsigned)gid);
                (void)llvm_value_type(ctx, st, stn, sizeof(stn));
                load_at(ctx, tmpaddr, stn, val, sizeof(val));
            }
            {
                uint32_t off = 0;
                if (!variant_field_offset(mod, opt, 1u, 0u, &off, NULL)) {
                    *err = "invalid slot option payload layout";
                    goto fail;
                }
                emit_gep_offset(ctx, sp, off, payaddr, sizeof(payaddr));
            }
            (void)llvm_value_type(ctx, st, stn, sizeof(stn));
            store_at(ctx, payaddr, stn, val);
            store_at(ctx, sp, "i32", "1");
            lb_fmt(&body, "  br label %%I%u_opt_done\n", (unsigned)pc);
            lb_fmt(&body, "I%u_opt_done:\n", (unsigned)pc);
            break;
        }
        case BC_MAKE_REF: {
            char lp[32];
            local_ptr_name((uint32_t)ins.operand, lp, sizeof(lp));
            slot_store_raw(ctx, (uint32_t)d, "ptr", lp);
            break;
        }
        case BC_MAKE_SLICE: {
            TypeId st = (TypeId)ins.operand;
            TypeId at;
            uint32_t n;
            char lp[32];
            char id0[32];
            char id1[32];
            uint32_t a, b, c;
            if ((size_t)st >= mod->ntypes || !is_slice_kind(mod, st) ||
                ins.imm >= fn->local_count) {
                *err = "invalid slice creation";
                goto fail;
            }
            at = fn->local_types[ins.imm];
            if ((size_t)at >= mod->ntypes ||
                mod->types[at].kind != (uint32_t)TY_ARRAY) {
                *err = "invalid slice source array";
                goto fail;
            }
            n = mod->types[at].array_len;
            local_ptr_name((uint32_t)ins.imm, lp, sizeof(lp));
            a = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_slice zeroinitializer, ptr %s, "
                   "0\n",
                   (unsigned)a, lp);
            b = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_slice %%t%u, i64 %u, 1\n",
                   (unsigned)b, (unsigned)a, (unsigned)n);
            c = b;
            (void)id0; (void)id1;
            (void)snprintf(scratch, sizeof(scratch), "%%t%u", (unsigned)c);
            slot_store(ctx, (uint32_t)d, st, scratch);
            break;
        }
        case BC_SLICE_NEW: {
            TypeId st = (TypeId)ins.operand;
            uint32_t count = (uint32_t)ins.imm;
            TypeId elem;
            TypeLayout tl;
            uint32_t base = (uint32_t)(d - (int32_t)count);
            uint32_t k;
            char p[32];
            char id0[32];
            char id1[32];
            char et[48];
            uint32_t pid, v;
            if ((size_t)st >= mod->ntypes || !is_slice_kind(mod, st)) {
                *err = "invalid slice literal type";
                goto fail;
            }
            elem = mod->types[st].base;
            if (!layout_type(mod, elem, &tl)) {
                *err = "invalid slice element layout";
                goto fail;
            }
            pid = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = call ptr @rt_slice_alloc(i64 %u, i64 %u)\n",
                   (unsigned)pid, (unsigned)count, (unsigned)tl.size);
            (void)snprintf(p, sizeof(p), "%%t%u", (unsigned)pid);
            (void)llvm_value_type(ctx, elem, et, sizeof(et));
            for (k = 0; k < count; k++) {
                char addr[32];
                char val[32];
                emit_gep_offset(ctx, p, (uint64_t)k * tl.size, addr,
                                sizeof(addr));
                slot_load(ctx, base + k, elem, val, sizeof(val));
                store_at(ctx, addr, et, val);
            }
            v = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_slice zeroinitializer, ptr %s, "
                   "0\n",
                   (unsigned)v, p);
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_slice %%t%u, i64 %u, 1\n",
                   (unsigned)(v + 1u), (unsigned)v, (unsigned)count);
            ctx->next_tmp++;
            (void)id0; (void)id1;
            (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                           (unsigned)(v + 1u));
            slot_store(ctx, base, st, scratch);
            break;
        }
        case BC_SLICE_GET: {
            TypeId st = stack_type_before(&an, pc, (uint32_t)d, d - 2);
            TypeId elem;
            TypeLayout tl;
            char sv[32];
            char p[32];
            char n[32];
            char idx[32];
            char bad1[32];
            char bad2[32];
            char bad3[32];
            char bad4[32];
            char bad[32];
            char offid[32];
            char addr[32];
            char et[48];
            char val[32];
            uint32_t id;
            if (st == TID_INVALID || !is_slice_kind(mod, st)) {
                *err = "invalid slice get type";
                goto fail;
            }
            elem = mod->types[st].base;
            (void)layout_type(mod, elem, &tl);
            slot_load(ctx, (uint32_t)(d - 2), st, sv, sizeof(sv));
            extract_slice(ctx, sv, p, sizeof(p), n, sizeof(n));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, idx, sizeof(idx));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)id, idx);
            (void)snprintf(bad1, sizeof(bad1), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp uge i64 %s, %s\n", (unsigned)id, idx,
                   n);
            (void)snprintf(bad2, sizeof(bad2), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp eq ptr %s, null\n", (unsigned)id, p);
            (void)snprintf(bad3, sizeof(bad3), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad1,
                   bad2);
            (void)snprintf(bad4, sizeof(bad4), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad4,
                   bad3);
            (void)snprintf(bad, sizeof(bad), "%%t%u", (unsigned)id);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %s, i32 11)\n", bad);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)tl.size);
            (void)snprintf(offid, sizeof(offid), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                   (unsigned)id, p, offid);
            (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)id);
            (void)llvm_value_type(ctx, elem, et, sizeof(et));
            load_at(ctx, addr, et, val, sizeof(val));
            slot_store(ctx, (uint32_t)(d - 2), elem, val);
            break;
        }
        case BC_DEREF_LOAD: {
            TypeId ref_ty = stack_type_before(&an, pc, (uint32_t)d, d - 1);
            TypeId base;
            char p[32];
            char val[32];
            char bt[48];
            if (ref_ty == TID_INVALID ||
                (!is_ref_kind(mod, ref_ty) && !is_ptr_kind(mod, ref_ty))) {
                *err = "invalid deref load type";
                goto fail;
            }
            base = mod->types[ref_ty].base;
            slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", p, sizeof(p));
            if (is_ptr_kind(mod, ref_ty)) {
                lb_fmt(&body, "  call void @rt_ptr_check(ptr %s)\n", p);
            }
            (void)llvm_value_type(ctx, base, bt, sizeof(bt));
            load_at(ctx, p, bt, val, sizeof(val));
            slot_store(ctx, (uint32_t)(d - 1), base, val);
            break;
        }
        case BC_DEREF_STORE: {
            TypeId ref_ty = stack_type_before(&an, pc, (uint32_t)d, d - 2);
            TypeId base;
            char p[32];
            char val[32];
            char bt[48];
            if (ref_ty == TID_INVALID ||
                (!is_ref_kind(mod, ref_ty) && !is_ptr_kind(mod, ref_ty))) {
                *err = "invalid deref store type";
                goto fail;
            }
            base = mod->types[ref_ty].base;
            slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", p, sizeof(p));
            if (is_ptr_kind(mod, ref_ty)) {
                lb_fmt(&body, "  call void @rt_ptr_check(ptr %s)\n", p);
            }
            (void)llvm_value_type(ctx, base, bt, sizeof(bt));
            slot_load(ctx, (uint32_t)(d - 1), base, val, sizeof(val));
            store_at(ctx, p, bt, val);
            break;
        }
        case BC_SLICE_SET: {
            TypeId st = stack_type_before(&an, pc, (uint32_t)d, d - 3);
            TypeId elem;
            TypeLayout tl;
            char sv[32];
            char p[32];
            char n[32];
            char idx[32];
            char bad1[32];
            char bad2[32];
            char bad3[32];
            char bad4[32];
            char bad[32];
            char offid[32];
            char addr[32];
            char et[48];
            char val[32];
            uint32_t id;
            if (st == TID_INVALID || !is_slice_kind(mod, st)) {
                *err = "invalid slice set type";
                goto fail;
            }
            if (mod->types[st].kind != (uint32_t)TY_SLICE_MUT) {
                *err = "slice write is not mutable";
                goto fail;
            }
            elem = mod->types[st].base;
            (void)layout_type(mod, elem, &tl);
            slot_load(ctx, (uint32_t)(d - 3), st, sv, sizeof(sv));
            extract_slice(ctx, sv, p, sizeof(p), n, sizeof(n));
            slot_load(ctx, (uint32_t)(d - 2), TID_I64, idx, sizeof(idx));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)id, idx);
            (void)snprintf(bad1, sizeof(bad1), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp uge i64 %s, %s\n", (unsigned)id, idx,
                   n);
            (void)snprintf(bad2, sizeof(bad2), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp eq ptr %s, null\n", (unsigned)id, p);
            (void)snprintf(bad3, sizeof(bad3), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad1,
                   bad2);
            (void)snprintf(bad4, sizeof(bad4), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad4,
                   bad3);
            (void)snprintf(bad, sizeof(bad), "%%t%u", (unsigned)id);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %s, i32 11)\n", bad);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, idx,
                   (unsigned)tl.size);
            (void)snprintf(offid, sizeof(offid), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = getelementptr i8, ptr %s, i64 %s\n",
                   (unsigned)id, p, offid);
            (void)snprintf(addr, sizeof(addr), "%%t%u", (unsigned)id);
            (void)llvm_value_type(ctx, elem, et, sizeof(et));
            slot_load(ctx, (uint32_t)(d - 1), elem, val, sizeof(val));
            store_at(ctx, addr, et, val);
            break;
        }
        case BC_SLICE_RANGE: {
            TypeId st = stack_type_before(&an, pc, (uint32_t)d, d - 3);
            TypeId elem;
            TypeLayout tl;
            char sv[32];
            char p[32];
            char n[32];
            char lo[32];
            char hi[32];
            char bad1[32];
            char bad2[32];
            char bad3[32];
            char bad4[32];
            char bad[32];
            char pnull[32];
            char pint[32];
            char poff[32];
            char newp[32];
            char newn[32];
            char outv[32];
            uint32_t id;
            if (st == TID_INVALID || !is_slice_kind(mod, st)) {
                *err = "invalid slice range type";
                goto fail;
            }
            elem = mod->types[st].base;
            (void)layout_type(mod, elem, &tl);
            slot_load(ctx, (uint32_t)(d - 3), st, sv, sizeof(sv));
            extract_slice(ctx, sv, p, sizeof(p), n, sizeof(n));
            slot_load(ctx, (uint32_t)(d - 2), TID_I64, lo, sizeof(lo));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, hi, sizeof(hi));
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp slt i64 %s, 0\n", (unsigned)id, lo);
            (void)snprintf(bad1, sizeof(bad1), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp slt i64 %s, %s\n", (unsigned)id, hi,
                   lo);
            (void)snprintf(bad2, sizeof(bad2), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp ugt i64 %s, %s\n", (unsigned)id, hi,
                   n);
            (void)snprintf(bad3, sizeof(bad3), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad1,
                   bad2);
            (void)snprintf(bad4, sizeof(bad4), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = or i1 %s, %s\n", (unsigned)id, bad4,
                   bad3);
            (void)snprintf(bad, sizeof(bad), "%%t%u", (unsigned)id);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %s, i32 11)\n", bad);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp eq ptr %s, null\n", (unsigned)id, p);
            (void)snprintf(pnull, sizeof(pnull), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = ptrtoint ptr %s to i64\n", (unsigned)id,
                   p);
            (void)snprintf(pint, sizeof(pint), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = mul i64 %s, %u\n", (unsigned)id, lo,
                   (unsigned)tl.size);
            (void)snprintf(poff, sizeof(poff), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = add i64 %s, %s\n", (unsigned)id, pint,
                   poff);
            (void)snprintf(poff, sizeof(poff), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = inttoptr i64 %s to ptr\n", (unsigned)id,
                   poff);
            (void)snprintf(newp, sizeof(newp), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = select i1 %s, ptr null, ptr %s\n",
                   (unsigned)id, pnull, newp);
            (void)snprintf(newp, sizeof(newp), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = sub i64 %s, %s\n", (unsigned)id, hi, lo);
            (void)snprintf(newn, sizeof(newn), "%%t%u", (unsigned)id);
            id = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_slice zeroinitializer, ptr %s, "
                   "0\n",
                   (unsigned)id, newp);
            id = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = insertvalue %%ag_slice %%t%u, i64 %s, 1\n",
                   (unsigned)id, (unsigned)(id - 1u), newn);
            (void)snprintf(outv, sizeof(outv), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)(d - 3), st, outv);
            break;
        }
        case BC_SLICE_LEN: {
            char sv[32];
            char p[32];
            char n[32];
            slot_load_raw(ctx, (uint32_t)(d - 1), "%ag_slice", sv,
                          sizeof(sv));
            extract_slice(ctx, sv, p, sizeof(p), n, sizeof(n));
            slot_store(ctx, (uint32_t)(d - 1), TID_I64, n);
            (void)p;
            break;
        }
        case BC_PTR_NULL:
            slot_store_raw(ctx, (uint32_t)d, "ptr", "null");
            break;
        case BC_PTR_ADD:
        case BC_PTR_SUB: {
            TypeId pt = (TypeId)ins.operand;
            TypeId elem;
            TypeLayout tl;
            char p[32];
            char n[32];
            char neff[32];
            char r[32];
            uint32_t id;
            if ((size_t)pt >= mod->ntypes || !is_ptr_kind(mod, pt)) {
                *err = "invalid pointer arithmetic type";
                goto fail;
            }
            elem = mod->types[pt].base;
            (void)layout_type(mod, elem, &tl);
            slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", p, sizeof(p));
            slot_load(ctx, (uint32_t)(d - 1), TID_I64, n, sizeof(n));
            if (op == BC_PTR_SUB) {
                uint32_t bad = ctx->next_tmp++;
                id = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = icmp eq i64 %s, -9223372036854775808\n",
                       (unsigned)bad, n);
                lb_fmt(&body, "  call void @ag_trap_if(i1 %%t%u, i32 3)\n",
                       (unsigned)bad);
                lb_fmt(&body, "  %%t%u = sub i64 0, %s\n", (unsigned)id, n);
                (void)snprintf(neff, sizeof(neff), "%%t%u", (unsigned)id);
            } else {
                (void)snprintf(neff, sizeof(neff), "%s", n);
            }
            id = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = call ptr @rt_ptr_add(ptr %s, i64 %s, i64 %u)\n",
                   (unsigned)id, p, neff, (unsigned)tl.size);
            (void)snprintf(r, sizeof(r), "%%t%u", (unsigned)id);
            slot_store_raw(ctx, (uint32_t)(d - 2), "ptr", r);
            break;
        }
        case BC_CAST: {
            TypeId src = stack_type_before(&an, pc, (uint32_t)d, d - 1);
            TypeId dst = (TypeId)ins.operand;
            TypeKind sk;
            TypeKind dk;
            if (src == TID_INVALID || (size_t)dst >= mod->ntypes) {
                *err = "invalid cast types";
                goto fail;
            }
            sk = (TypeKind)mod->types[src].kind;
            dk = (TypeKind)mod->types[dst].kind;
            if (typekind_is_shared_reborrow(sk, dk)) {
                break; /* same view, narrower permission */
            }
            if (dk == TY_PTR || dk == TY_PTR_MUT) {
                char p[32];
                if (sk == TY_SLICE_SHARED || sk == TY_SLICE_MUT) {
                    char sv[32];
                    char n[32];
                    slot_load(ctx, (uint32_t)(d - 1), src, sv, sizeof(sv));
                    extract_slice(ctx, sv, p, sizeof(p), n, sizeof(n));
                    (void)n;
                } else if (sk == TY_REF_SHARED || sk == TY_REF_MUT ||
                           sk == TY_PTR || sk == TY_PTR_MUT) {
                    slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", p, sizeof(p));
                } else {
                    *err = "invalid pointer cast source";
                    goto fail;
                }
                slot_store_raw(ctx, (uint32_t)(d - 1), "ptr", p);
                break;
            }
            if (dk != TY_I32 && dk != TY_I64 && dk != TY_U32 &&
                dk != TY_U64 && dk != TY_F32 && dk != TY_F64) {
                *err = "invalid cast target";
                goto fail;
            }
            if (sk == TY_F32 || sk == TY_F64) {
                char sv[32];
                char outv[32];
                uint32_t id;
                TypeId dtype;
                slot_load(ctx, (uint32_t)(d - 1), src, sv, sizeof(sv));
                id = ctx->next_tmp++;
                if (dk == TY_F32) {
                    dtype = TID_F32;
                    if (sk == TY_F32) {
                        (void)snprintf(outv, sizeof(outv), "%s", sv);
                    } else {
                        lb_fmt(&body,
                               "  %%t%u = call float @ag_f32_from_f64("
                               "double %s)\n",
                               (unsigned)id, sv);
                        (void)snprintf(outv, sizeof(outv), "%%t%u",
                                       (unsigned)id);
                    }
                } else if (dk == TY_F64) {
                    dtype = TID_F64;
                    if (sk == TY_F64) {
                        (void)snprintf(outv, sizeof(outv), "%s", sv);
                    } else {
                        lb_fmt(&body,
                               "  %%t%u = call double @ag_f64_from_f32("
                               "float %s)\n",
                               (unsigned)id, sv);
                        (void)snprintf(outv, sizeof(outv), "%%t%u",
                                       (unsigned)id);
                    }
                } else {
                    const char *dty;
                    const char *h;
                    if (dk == TY_I32) {
                        dtype = TID_I32;
                        dty = "i32";
                        h = sk == TY_F32 ? "ag_f32_to_i32" : "ag_f64_to_i32";
                    } else if (dk == TY_U32) {
                        dtype = TID_U32;
                        dty = "i32";
                        h = sk == TY_F32 ? "ag_f32_to_u32" : "ag_f64_to_u32";
                    } else if (dk == TY_I64) {
                        dtype = TID_I64;
                        dty = "i64";
                        h = sk == TY_F32 ? "ag_f32_to_i64" : "ag_f64_to_i64";
                    } else {
                        dtype = TID_U64;
                        dty = "i64";
                        h = sk == TY_F32 ? "ag_f32_to_u64" : "ag_f64_to_u64";
                    }
                    lb_fmt(&body, "  %%t%u = call %s @%s(%s %s)\n",
                           (unsigned)id, dty, h,
                           sk == TY_F32 ? "float" : "double", sv);
                    (void)snprintf(outv, sizeof(outv), "%%t%u",
                                   (unsigned)id);
                }
                slot_store(ctx, (uint32_t)(d - 1), dtype, outv);
                break;
            }
            if (sk != TY_BOOL && sk != TY_I32 && sk != TY_I64 &&
                sk != TY_U32 && sk != TY_U64) {
                *err = "invalid cast source";
                goto fail;
            }
            {
                char sv[32];
                char raw[32];
                char outv[32];
                uint32_t id;
                slot_load(ctx, (uint32_t)(d - 1), src, sv, sizeof(sv));
                if (sk == TY_BOOL) {
                    id = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = zext i8 %s to i64\n",
                           (unsigned)id, sv);
                    (void)snprintf(raw, sizeof(raw), "%%t%u", (unsigned)id);
                } else if (sk == TY_I32) {
                    id = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = sext i32 %s to i64\n",
                           (unsigned)id, sv);
                    (void)snprintf(raw, sizeof(raw), "%%t%u", (unsigned)id);
                } else if (sk == TY_U32) {
                    id = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = zext i32 %s to i64\n",
                           (unsigned)id, sv);
                    (void)snprintf(raw, sizeof(raw), "%%t%u", (unsigned)id);
                } else {
                    (void)snprintf(raw, sizeof(raw), "%s", sv);
                }
                if (dk == TY_F32 || dk == TY_F64) {
                    bool signed_src = sk == TY_I32 || sk == TY_I64;
                    id = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = %s i64 %s to %s\n",
                           (unsigned)id, signed_src ? "sitofp" : "uitofp",
                           raw, dk == TY_F32 ? "float" : "double");
                    (void)snprintf(outv, sizeof(outv), "%%t%u", (unsigned)id);
                    slot_store(ctx, (uint32_t)(d - 1), dst, outv);
                } else if (dk == TY_I32 || dk == TY_U32) {
                    id = ctx->next_tmp++;
                    lb_fmt(&body, "  %%t%u = trunc i64 %s to i32\n",
                           (unsigned)id, raw);
                    (void)snprintf(outv, sizeof(outv), "%%t%u", (unsigned)id);
                    slot_store(ctx, (uint32_t)(d - 1), dst, outv);
                } else {
                    slot_store(ctx, (uint32_t)(d - 1), dst, raw);
                }
            }
            break;
        }
        case BC_SPAWN: {
            const BcFunction *callee = &mod->funcs[ins.operand];
            uint32_t nargs = (uint32_t)(ins.imm & BC_SPAWN_NARGS_MASK);
            bool is_async = (ins.imm & BC_SPAWN_ASYNC_FLAG) != 0;
            uint32_t base = (uint32_t)(d - (int32_t)nargs);
            uint32_t k;
            uint32_t size = 1;
            uint32_t align = 1;
            char argp[32];
            uint32_t aid;
            if (!struct_layout_of_types(mod, callee->local_types,
                                        callee->nparams, &size, &align)) {
                *err = "invalid spawn argument layout";
                goto fail;
            }
            (void)align;
            aid = ctx->next_tmp++;
            lb_fmt(&body,
                   "  %%t%u = call ptr @rt_alloc_checked(i64 %u)\n",
                   (unsigned)aid, (unsigned)size);
            (void)snprintf(argp, sizeof(argp), "%%t%u", (unsigned)aid);
            {
                uint32_t off = 0;
                if (callee->nparams == 0) {
                    store_at(ctx, argp, "i8", "0");
                }
                for (k = 0; k < nargs && k < callee->nparams; k++) {
                    TypeLayout fl;
                    uint64_t off64 = off;
                    char pt[48];
                    char val[32];
                    char addr[32];
                    if (is_ref_kind(mod, callee->local_types[k])) {
                        fl.size = AEGIR_LAYOUT_PTR_SIZE;
                        fl.align = AEGIR_LAYOUT_PTR_SIZE;
                    } else if (!layout_type(mod, callee->local_types[k], &fl)) {
                        *err = "invalid spawn parameter layout";
                        goto fail;
                    }
                    off64 = (off64 + fl.align - 1u) / fl.align * fl.align;
                    (void)llvm_param_type(ctx, callee->local_types[k], pt,
                                          sizeof(pt));
                    slot_load(ctx, base + k, callee->local_types[k], val,
                              sizeof(val));
                    {
                        uint32_t gid = ctx->next_tmp++;
                        lb_fmt(&body,
                               "  %%t%u = getelementptr i8, ptr %s, i64 %llu\n",
                               (unsigned)gid, argp,
                               (unsigned long long)off64);
                        (void)snprintf(addr, sizeof(addr), "%%t%u",
                                       (unsigned)gid);
                    }
                    store_at(ctx, addr, pt, val);
                    off = (uint32_t)(off64 + fl.size);
                }
            }
            {
                uint32_t rid = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = call ptr @%s(ptr @ag_spawn_trampoline_%u, "
                       "ptr %s)\n",
                       (unsigned)rid,
                       is_async ? "rt_task_spawn" : "rt_thread_spawn",
                       (unsigned)ins.operand, argp);
                (void)snprintf(scratch, sizeof(scratch), "%%t%u",
                               (unsigned)rid);
                slot_store(ctx, base, TID_THREAD, scratch);
            }
            break;
        }
        case BC_SCOPE_ENTER:
            lb_str(&body, "  call void @rt_scope_enter()\n");
            break;
        case BC_SCOPE_EXIT:
            lb_str(&body, "  call void @rt_scope_exit()\n");
            break;
        case BC_SCOPE_TRACK: {
            char th[32];
            slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", th, sizeof(th));
            lb_fmt(&body, "  call void @rt_scope_track(ptr %s)\n", th);
            break;
        }
        case BC_SELECT_BEGIN:
            lb_str(&body, "  call void @rt_select_begin()\n");
            break;
        case BC_SELECT_ARM: {
            if (ins.operand == 0u) {
                char ch[32];
                char outp[32];
                slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", ch, sizeof(ch));
                slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", outp,
                              sizeof(outp));
                lb_fmt(&body,
                       "  call void @rt_select_add_recv(ptr %s, ptr %s)\n",
                       ch, outp);
            } else if (ins.operand == 1u) {
                char ch[32];
                char addr[32];
                slot_load_raw(ctx, (uint32_t)(d - 2), "ptr", ch, sizeof(ch));
                slot_ptr(ctx, (uint32_t)(d - 1), addr, sizeof(addr));
                lb_fmt(&body,
                       "  call void @rt_select_add_send(ptr %s, ptr %s)\n",
                       ch, addr);
            } else if (ins.operand == 2u) {
                char ch[32];
                slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", ch, sizeof(ch));
                lb_fmt(&body,
                       "  call void @rt_select_add_closed(ptr %s)\n", ch);
            } else {
                lb_str(&body, "  call void @rt_select_add_default()\n");
            }
            break;
        }
        case BC_SELECT_RUN: {
            uint32_t id = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = call i64 @rt_select_run()\n",
                   (unsigned)id);
            (void)snprintf(scratch, sizeof(scratch), "%%t%u", (unsigned)id);
            slot_store(ctx, (uint32_t)d, TID_I64, scratch);
            break;
        }
        case BC_RETURN_VALUE: {
            char rty[48];
            char val[32];
            if (ctx->track_frames) {
                lb_str(&body, "  call void @ag_frame_leave()\n");
            }
            if (fn->ret_type == TID_VOID) {
                lb_str(&body, "  ret void\n");
            } else {
                (void)llvm_value_type(ctx, fn->ret_type, rty, sizeof(rty));
                slot_load(ctx, (uint32_t)(d - 1), fn->ret_type, val,
                          sizeof(val));
                lb_fmt(&body, "  ret %s %s\n", rty, val);
            }
            closed = true;
            break;
        }
        case BC_RETURN_VOID:
            if (ctx->track_frames) {
                lb_str(&body, "  call void @ag_frame_leave()\n");
            }
            lb_str(&body, "  ret void\n");
            closed = true;
            break;
        case BC_TRAP_INTERNAL:
            lb_str(&body, "  call void @rt_trap(i32 0)\n  unreachable\n");
            closed = true;
            break;
        case BC_CONTRACT_CHECK: {
            int trap_code;
            char b[32];
            uint32_t cid;
            switch ((ContractKind)ins.operand) {
            case CONTRACT_REQUIRES: trap_code = (int)RT_TRAP_R0006; break;
            case CONTRACT_ENSURES: trap_code = (int)RT_TRAP_R0007; break;
            case CONTRACT_INVARIANT: trap_code = (int)RT_TRAP_R0008; break;
            case CONTRACT_DECREASES: trap_code = (int)RT_TRAP_R0009; break;
            default:
                *err = "invalid contract check";
                goto fail;
            }
            slot_load(ctx, (uint32_t)(d - 1), TID_BOOL, b, sizeof(b));
            cid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = icmp eq i8 %s, 0\n", (unsigned)cid, b);
            lb_fmt(&body, "  call void @ag_trap_if(i1 %%t%u, i32 %d)\n",
                   (unsigned)cid, trap_code);
            break;
        }
        case BC_THROW: {
            TypeId et = (TypeId)ins.operand;
            char storage[32];
            char tag[32];
            char strp[32];
            char strn[32];
            char ival[32];
            char taggerp[32];
            char spf[32];
            char snf[32];
            char ivf[32];
            char is0[32];
            uint32_t off0 = 0;
            uint32_t off1 = 0;
            uint32_t offn0 = 0;
            uint32_t offn1 = 0;
            if ((size_t)et >= mod->ntypes || d < 1) {
                *err = "invalid throw";
                goto fail;
            }
            if (ctx->recursive[et]) {
                char sp[32];
                slot_ptr(ctx, (uint32_t)(d - 1), sp, sizeof(sp));
                load_at(ctx, sp, "ptr", storage, sizeof(storage));
            } else {
                slot_ptr(ctx, (uint32_t)(d - 1), storage, sizeof(storage));
            }
            if (!variant_field_offset(mod, et, 0u, 0u, &off0, NULL) ||
                !variant_field_offset(mod, et, 1u, 0u, &off1, NULL)) {
                *err = "invalid error enum layout";
                goto fail;
            }
            emit_gep_offset(ctx, storage, 0, taggerp, sizeof(taggerp));
            load_at(ctx, taggerp, "i32", tag, sizeof(tag));
            emit_gep_offset(ctx, storage, off0, spf, sizeof(spf));
            load_at(ctx, spf, "ptr", strp, sizeof(strp));
            emit_gep_offset(ctx, storage, (uint64_t)off0 + 8u, snf, sizeof(snf));
            load_at(ctx, snf, "i32", strn, sizeof(strn));
            emit_gep_offset(ctx, storage, off1, ivf, sizeof(ivf));
            load_at(ctx, ivf, "i64", ival, sizeof(ival));
            {
                uint32_t id = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp eq i32 %s, 0\n", (unsigned)id,
                       tag);
                (void)snprintf(is0, sizeof(is0), "%%t%u", (unsigned)id);
            }
            lb_fmt(&body,
                   "  call void @ag_throw(i32 %s, i1 %s, ptr %s, i32 %s, "
                   "i64 %s)\n",
                   tag, is0, strp, strn, ival);
            (void)offn0; (void)offn1;
            break;
        }
        case BC_EXC_CHECK: {
            char pend[32];
            char cond[32];
            uint32_t pid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = call i8 @ag_exc_pending()\n",
                   (unsigned)pid);
            (void)snprintf(pend, sizeof(pend), "%%t%u", (unsigned)pid);
            {
                uint32_t cid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp ne i8 %s, 0\n", (unsigned)cid,
                       pend);
                (void)snprintf(cond, sizeof(cond), "%%t%u", (unsigned)cid);
            }
            lb_fmt(&body, "  br i1 %s, label %%L%u, label %%L%u\n", cond,
                   (unsigned)ins.operand, (unsigned)(pc + 1u));
            closed = true;
            break;
        }
        case BC_EXC_TAKE: {
            uint32_t lslot = ins.operand;
            TypeId et = (TypeId)ins.imm;
            char lp[32];
            uint32_t eid;
            char tag[32];
            char sp[32];
            char sn[32];
            char iv[32];
            char is0[32];
            uint32_t off0 = 0;
            uint32_t off1 = 0;
            char addr[32];
            if ((size_t)et >= mod->ntypes || lslot >= fn->local_count) {
                *err = "invalid exception binding";
                goto fail;
            }
            if (!variant_field_offset(mod, et, 0u, 0u, &off0, NULL) ||
                !variant_field_offset(mod, et, 1u, 0u, &off1, NULL)) {
                *err = "invalid error enum layout";
                goto fail;
            }
            local_ptr_name(lslot, lp, sizeof(lp));
            eid = ctx->next_tmp++;
            lb_fmt(&body, "  %%t%u = call %%RtException @rt_exc_take()\n",
                   (unsigned)eid);
            {
                uint32_t x1 = ctx->next_tmp++;
                uint32_t x2 = ctx->next_tmp++;
                uint32_t x3 = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = extractvalue %%RtException %%t%u, 0\n",
                       (unsigned)x1, (unsigned)eid);
                lb_fmt(&body,
                       "  %%t%u = extractvalue %%RtException %%t%u, 1\n",
                       (unsigned)x2, (unsigned)eid);
                lb_fmt(&body,
                       "  %%t%u = extractvalue %%RtException %%t%u, 2\n",
                       (unsigned)x3, (unsigned)eid);
                (void)snprintf(tag, sizeof(tag), "%%t%u", (unsigned)x1);
                (void)snprintf(sp, sizeof(sp), "%%t%u", (unsigned)x2);
                (void)snprintf(sn, sizeof(sn), "%%t%u", (unsigned)x3);
            }
            {
                uint32_t vid = ctx->next_tmp++;
                lb_fmt(&body,
                       "  %%t%u = extractvalue %%RtException %%t%u, 3\n",
                       (unsigned)vid, (unsigned)eid);
                (void)snprintf(iv, sizeof(iv), "%%t%u", (unsigned)vid);
            }
            emit_gep_offset(ctx, lp, 0, addr, sizeof(addr));
            store_at(ctx, addr, "i32", tag);
            {
                uint32_t cid = ctx->next_tmp++;
                lb_fmt(&body, "  %%t%u = icmp eq i32 %s, 0\n", (unsigned)cid,
                       tag);
                (void)snprintf(is0, sizeof(is0), "%%t%u", (unsigned)cid);
            }
            lb_fmt(&body,
                   "  br i1 %s, label %%I%u_exstr, label %%I%u_exi64\n", is0,
                   (unsigned)pc, (unsigned)pc);
            lb_fmt(&body, "I%u_exstr:\n", (unsigned)pc);
            emit_gep_offset(ctx, lp, off0, addr, sizeof(addr));
            store_at(ctx, addr, "ptr", sp);
            emit_gep_offset(ctx, lp, (uint64_t)off0 + 8u, addr, sizeof(addr));
            store_at(ctx, addr, "i32", sn);
            lb_fmt(&body, "  br label %%I%u_exdone\n", (unsigned)pc);
            lb_fmt(&body, "I%u_exi64:\n", (unsigned)pc);
            emit_gep_offset(ctx, lp, off1, addr, sizeof(addr));
            store_at(ctx, addr, "i64", iv);
            lb_fmt(&body, "  br label %%I%u_exdone\n", (unsigned)pc);
            lb_fmt(&body, "I%u_exdone:\n", (unsigned)pc);
            break;
        }
        case BC_BOX_FREE: {
            char bp[32];
            slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", bp, sizeof(bp));
            lb_fmt(&body, "  call void @rt_box_free(ptr %s)\n", bp);
            break;
        }
        case BC_BOX_NONNULL: {
            char bp[32];
            int cid = (int)(ctx->next_tmp++);
            slot_load_raw(ctx, (uint32_t)(d - 1), "ptr", bp, sizeof(bp));
            lb_fmt(&body, "  %%t%d = icmp ne ptr %s, null\n", cid, bp);
            (void)snprintf(bp, sizeof(bp), "%%t%d", cid);
            slot_store_raw(ctx, (uint32_t)(d - 1), "i1", bp);
            break;
        }
        case BC_STR_RETAIN: {
            char sv[32];
            char p[32];
            char n[32];
            slot_load(ctx, (uint32_t)(d - 1), TID_STR, sv, sizeof(sv));
            extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
            lb_fmt(&body, "  call void @rt_str_retain(ptr %s, i32 %s)\n", p, n);
            break;
        }
        case BC_STR_RELEASE: {
            char sv[32];
            char p[32];
            char n[32];
            slot_load(ctx, (uint32_t)(d - 1), TID_STR, sv, sizeof(sv));
            extract_str(ctx, sv, p, sizeof(p), n, sizeof(n));
            lb_fmt(&body, "  call void @rt_str_release(ptr %s, i32 %s)\n", p, n);
            break;
        }
        case BC_ZERO: {
            char ty[48];
            char zl[32];
            TypeId zt = (TypeId)ins.operand;
            (void)llvm_value_type(ctx, zt, ty, sizeof(ty));
            zero_literal(ty, zl, sizeof(zl));
            slot_store(ctx, (uint32_t)d, zt, zl);
            break;
        }
        default:
            *err = "unsupported opcode while emitting LLVM IR";
            goto fail;
        }
    }
    if (!closed) {
        lb_str(&body, "  call void @rt_trap(i32 0)\n  unreachable\n");
    }
    if (body.failed || out_body->failed) {
        *err = "out of memory emitting LLVM IR";
        goto fail;
    }
    lb_bytes(out_body, body.data != NULL ? body.data : "", body.len);
    lb_free(&body);
    analysis_free(&an);
    return true;
fail:
    lb_free(&body);
    analysis_free(&an);
    return false;
}

/* Emit a full function definition (signature + prologue + body). */
static bool emit_function(LlvmCtx *ctx, uint32_t fi, LBuf *b,
                          const char **err) {
    const BcModule *mod = ctx->mod;
    const BcFunction *fn = &mod->funcs[fi];
    LBuf fbody;
    bool ok;
    lb_init(&fbody);
    if (ctx->dbg_buf != NULL) {
        uint32_t start_line = 1u;
        uint32_t pc;
        for (pc = 0; pc < fn->code_len; pc++) {
            if (fn->code[pc].line != 0u) {
                start_line = fn->code[pc].line;
                break;
            }
        }
        ctx->cur_sub_mdid = ctx->next_mdid++;
        ctx->cur_sub_line = start_line;
        lb_fmt(ctx->dbg_buf, "!%u = distinct !DISubprogram(name: ",
               (unsigned)ctx->cur_sub_mdid);
        lb_dwarf_string(ctx->dbg_buf, fn->name, fn->name_len);
        lb_fmt(ctx->dbg_buf,
               ", scope: !4, file: !4, line: %u, type: !6, scopeLine: %u, "
               "spFlags: DISPFlagDefinition, unit: !0)\n",
               (unsigned)start_line, (unsigned)start_line);
    }
    lb_fmt(b, "define %s", ctx->split ? "" : "internal ");
    emit_fn_signature(ctx, b, fi, true);
    if (ctx->dbg_buf != NULL) {
        lb_fmt(b, " !dbg !%u", (unsigned)ctx->cur_sub_mdid);
    }
    lb_str(b, " {\n");
    ok = emit_function_body(ctx, fi, &fbody, err);
    if (!ok) {
        lb_free(&fbody);
        return false;
    }
    lb_fmt(b, "entry:\n");
    (void)fn;
    /* emit_function_body wrote its own entry label; strip the duplicate. */
    {
        const char *body = fbody.data != NULL ? fbody.data : "";
        size_t blen = fbody.len;
        LBuf processed;
        if (strncmp(body, "entry:\n", 7) == 0) {
            body += 7;
            blen -= 7;
        }
        if (ctx->dbg_buf != NULL) {
            lb_init(&processed);
            if (!process_dbg_body(body, blen, &processed)) {
                lb_free(&processed);
                lb_free(&fbody);
                *err = "out of memory emitting LLVM debug metadata";
                return false;
            }
            lb_bytes(b, processed.data != NULL ? processed.data : "",
                     processed.len);
            lb_free(&processed);
        } else {
            lb_bytes(b, body, blen);
        }
    }
    lb_str(b, "}\n\n");
    lb_free(&fbody);
    return true;
}

static const char *llvm_target_triple(void) {
#if defined(__x86_64__) && defined(__linux__)
    return "x86_64-unknown-linux-gnu";
#elif defined(__aarch64__) && defined(__linux__)
    return "aarch64-unknown-linux-gnu";
#elif defined(__x86_64__) && defined(__APPLE__)
    return "x86_64-apple-macosx";
#else
    return "x86_64-unknown-linux-gnu";
#endif
}

static void emit_main_wrapper(LlvmCtx *ctx, LBuf *b) {
    const BcModule *mod = ctx->mod;
    uint32_t mi = mod->main_index;
    uint32_t sub = 0;
    uint32_t loc = 0;
    char dsuf[32];
    char fdsuf[32];
    if (ctx->dbg_buf != NULL) {
        sub = ctx->next_mdid++;
        loc = ctx->next_mdid++;
        lb_fmt(ctx->dbg_buf,
               "!%u = distinct !DISubprogram(name: \"main\", scope: !4, "
               "file: !4, line: 1, type: !6, scopeLine: 1, "
               "spFlags: DISPFlagDefinition, unit: !0)\n",
               (unsigned)sub);
        lb_fmt(ctx->dbg_buf,
               "!%u = !DILocation(line: 1, column: 1, scope: !%u)\n",
               (unsigned)loc, (unsigned)sub);
        (void)snprintf(dsuf, sizeof(dsuf), ", !dbg !%u", (unsigned)loc);
        (void)snprintf(fdsuf, sizeof(fdsuf), " !dbg !%u", (unsigned)sub);
    } else {
        dsuf[0] = '\0';
        fdsuf[0] = '\0';
    }
    lb_fmt(b, "define i32 @main(i32 %%argc, ptr %%argv)%s {\n", fdsuf);
    lb_str(b, "entry:\n");
    lb_fmt(b,
           "  store i8 %d, ptr @rt_trap_report_frames, align 1%s\n",
           ctx->trap_frames ? 1 : 0, dsuf);
    lb_fmt(b,
           "  call void @rt_set_program_args(i32 %%argc, ptr %%argv)%s\n",
           dsuf);
    if (mod->init_index != UINT32_MAX) {
        char rt[48];
        (void)llvm_value_type(ctx, mod->funcs[mod->init_index].ret_type, rt,
                              sizeof(rt));
        lb_str(b, "  call ");
        lb_fmt(b, "%s @", rt);
        emit_fn_symbol(b, mod, mod->init_index);
        lb_fmt(b, "()%s\n", dsuf);
    }
    lb_str(b, "  %ag_rc = call i32 @");
    emit_fn_symbol(b, mod, mi);
    lb_fmt(b, "()%s\n", dsuf);
    if (mod->fini_index != UINT32_MAX) {
        char rt[48];
        (void)llvm_value_type(ctx, mod->funcs[mod->fini_index].ret_type, rt,
                              sizeof(rt));
        lb_str(b, "  call ");
        lb_fmt(b, "%s @", rt);
        emit_fn_symbol(b, mod, mod->fini_index);
        lb_fmt(b, "()%s\n", dsuf);
    }
    lb_fmt(b, "  %%ag_pend = call i8 @ag_exc_pending()%s\n", dsuf);
    lb_fmt(b, "  %%ag_pbad = icmp ne i8 %%ag_pend, 0%s\n", dsuf);
    lb_fmt(b, "  br i1 %%ag_pbad, label %%ag_uncaught, label %%ag_return%s\n",
           dsuf);
    lb_str(b, "ag_uncaught:\n");
    lb_fmt(b, "  call void @rt_exc_trap_uncaught()%s\n", dsuf);
    lb_fmt(b, "  unreachable%s\n", dsuf);
    lb_str(b, "ag_return:\n");
    lb_fmt(b, "  %%ag_mask = and i32 %%ag_rc, 255%s\n", dsuf);
    lb_fmt(b, "  ret i32 %%ag_mask%s\n", dsuf);
    lb_str(b, "}\n");
}

static bool emit_module_impl(const BcModule *mod, const EmitLlvmOptions *opts,
                             LBuf *out, const char **err) {
    LlvmCtx ctx;
    LBuf dbg;
    uint32_t i;
    bool ok = true;
    lb_init(&dbg);
    memset(&ctx, 0, sizeof(ctx));
    ctx.mod = mod;
    ctx.opts = opts;
    ctx.trap_frames = opts != NULL && opts->trap_frames;
    ctx.track_frames = ctx.trap_frames || module_has_throw(mod);
    ctx.source_path = (opts != NULL && opts->source_path != NULL)
                          ? opts->source_path : "<unknown>";
    ctx.split = opts != NULL && opts->emit_defs != NULL;
    ctx.emit_defs = opts != NULL ? opts->emit_defs : NULL;
    ctx.emit_main = ctx.split ? (opts != NULL && opts->emit_main) : true;
    ctx.define_globals = ctx.split ? (opts != NULL && opts->define_globals)
                                   : true;
    if (mod->ntypes < AEGIR_BUILTIN_TYPE_COUNT) {
        *err = "module missing builtin type table";
        return false;
    }
    ctx.layouts = (TypeLayout *)calloc(mod->ntypes == 0 ? 1u : mod->ntypes,
                                       sizeof(TypeLayout));
    ctx.recursive = (bool *)calloc(mod->ntypes == 0 ? 1u : mod->ntypes,
                                   sizeof(bool));
    ctx.closures = (LlvmClosureInfo *)calloc(
        mod->nfuncs == 0 ? 1u : mod->nfuncs, sizeof(LlvmClosureInfo));
    if (ctx.layouts == NULL || ctx.recursive == NULL ||
        ctx.closures == NULL) {
        free(ctx.layouts);
        free(ctx.recursive);
        free(ctx.closures);
        *err = "out of memory emitting LLVM IR";
        return false;
    }
    for (i = 0; i < mod->ntypes; i++) {
        TypeLayout tl;
        if (!layout_type(mod, (TypeId)i, &tl)) {
            tl.size = 8;
            tl.align = 8;
        }
        ctx.layouts[i] = tl;
        ctx.recursive[i] = layout_type_is_recursive(mod, (TypeId)i);
    }
    if (!collect_closure_info(&ctx, err)) {
        free(ctx.layouts);
        free(ctx.recursive);
        free_closure_info(&ctx);
        return false;
    }
    {
        uint32_t max = 16u;
        for (i = 0; i < mod->ntypes; i++) {
            if (ctx.layouts[i].size > max) {
                max = ctx.layouts[i].size;
            }
        }
        ctx.slot_size = max;
    }
    {
        const char *srcp = ctx.source_path != NULL ? ctx.source_path
                                                   : "<unknown>";
        lb_fmt(&dbg, "!0 = distinct !DICompileUnit(language: DW_LANG_C11, "
                     "file: !4, producer: \"Aegir %s\", isOptimized: false, "
                     "runtimeVersion: 0, emissionKind: FullDebug)\n",
               AEGIR_VERSION);
        lb_str(&dbg, "!1 = !{i32 2, !\"Dwarf Version\", i32 4}\n");
        lb_str(&dbg, "!2 = !{i32 2, !\"Debug Info Version\", i32 3}\n");
        lb_str(&dbg, "!3 = !{i32 1, !\"wchar_size\", i32 4}\n");
        lb_str(&dbg, "!4 = !DIFile(filename: ");
        lb_dwarf_string(&dbg, (const uint8_t *)srcp, strlen(srcp));
        lb_str(&dbg, ", directory: \".\")\n");
        lb_str(&dbg, "!5 = !DIBasicType(name: \"int\", size: 32, "
                     "encoding: DW_ATE_signed)\n");
        lb_str(&dbg, "!6 = !DISubroutineType(types: !7)\n");
        lb_str(&dbg, "!7 = !{!5}\n");
        lb_str(&dbg, "!llvm.dbg.cu = !{!0}\n");
        lb_str(&dbg, "!llvm.module.flags = !{!1, !2, !3}\n");
        ctx.dbg_buf = &dbg;
        ctx.next_mdid = 8u;
        ctx.cur_sub_mdid = 0u;
    }
    lb_str(out, "; Generated by Aegir direct LLVM backend. Do not edit.\n");
    lb_fmt(out, "source_filename = \"aegir-generated\"\n");
    lb_fmt(out, "target triple = \"%s\"\n\n", llvm_target_triple());
    if (!emit_type_defs(&ctx, out, err)) {
        ok = false;
        goto done;
    }
    emit_globals(&ctx, out);
    lb_str(out, "\n");
    emit_string_tables(mod, out);
    emit_source_constants(&ctx, out);
    emit_runtime_decls(out);
    emit_helper_defs(out, ctx.track_frames);
    if (!emit_spawn_support(&ctx, out, err)) {
        ok = false;
        goto done;
    }
    if (!emit_cb_trampolines(&ctx, out, err)) {
        ok = false;
        goto done;
    }
    if (!emit_closure_support(&ctx, out, err)) {
        ok = false;
        goto done;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        if (defined_here(&ctx, i)) {
            continue;
        }
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            LlvmAbiInfo ret_info;
            char ret_ty[64];
            if (!abi_c_return_type(&ctx, fn->ret_type, &ret_info, ret_ty,
                                   sizeof(ret_ty))) {
                *err = "invalid C ABI return type in extern declaration";
                ok = false;
                goto done;
            }
            lb_str(out, "declare ");
            lb_fmt(out, "%s @", ret_ty);
            lb_bytes(out, fn->name, fn->name_len);
            lb_str(out, "(");
            if (!emit_c_abi_param_list(&ctx, out, fn->local_types,
                                       fn->nparams, fn->ret_type, "ag_p",
                                       false, err)) {
                ok = false;
                goto done;
            }
            lb_str(out, ")\n");
        } else {
            lb_str(out, "declare ");
            emit_fn_signature(&ctx, out, i, false);
            lb_str(out, "\n");
        }
    }
    if (mod->nfuncs > 0) {
        lb_str(out, "\n");
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (!defined_here(&ctx, i)) {
            continue;
        }
        if (!emit_function(&ctx, i, out, err)) {
            ok = false;
            goto done;
        }
    }
    if (!emit_export_wrappers(&ctx, out, err)) {
        ok = false;
        goto done;
    }
    if (ctx.emit_main) {
        if (mod->main_index >= mod->nfuncs) {
            *err = "missing main function while emitting LLVM IR";
            ok = false;
            goto done;
        }
        emit_main_wrapper(&ctx, out);
    }
    lb_str(out, "\n");
    lb_bytes(out, dbg.data != NULL ? dbg.data : "", dbg.len);
    lb_free(&dbg);
    ctx.dbg_buf = NULL;
done:
    lb_free(&dbg);
    free_closure_info(&ctx);
    free(ctx.layouts);
    free(ctx.recursive);
    return ok;
}

bool emit_llvm_module(const BcModule *mod, const EmitLlvmOptions *opts,
                      char **out_data, size_t *out_len, const char **err) {
    LBuf b;
    bool ok;
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (mod == NULL) {
        *err = "missing module";
        return false;
    }
    lb_init(&b);
    ok = emit_module_impl(mod, opts, &b, err);
    if (!ok || b.failed) {
        if (!ok && *err == NULL) {
            *err = "LLVM IR emission failed";
        }
        lb_free(&b);
        return false;
    }
    if (b.data == NULL) {
        b.data = (char *)malloc(1u);
        if (b.data == NULL) {
            *err = "out of memory emitting LLVM IR";
            return false;
        }
        b.data[0] = '\0';
        b.len = 0;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}
