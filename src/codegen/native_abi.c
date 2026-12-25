#include "codegen/native_abi.h"

#include <string.h>

#include "ir/layout.h"
#include "sema/sema.h"

static bool is_aggregate_kind(const BcModule *mod, TypeId id) {
    return mod->types[id].kind == (uint32_t)TY_STRUCT ||
           mod->types[id].kind == (uint32_t)TY_ENUM ||
           mod->types[id].kind == (uint32_t)TY_ARRAY;
}

static uint32_t align_up_u32(uint32_t v, uint32_t a) {
    return a <= 1u ? v : (v + a - 1u) / a * a;
}

static void merge_class(AbiClass *slot, AbiClass c) {
    if (*slot == ABI_NONE) {
        *slot = c;
    } else if (*slot == ABI_FP && c == ABI_INT) {
        *slot = ABI_INT;
    } else if (*slot == ABI_INT) {
        *slot = ABI_INT;
    }
}

static bool enum_field_offset(const BcModule *mod, TypeId id,
                              uint32_t variant, uint32_t field,
                              uint32_t *out_off, TypeLayout *out_fl) {
    const BcTypeDef *td;
    uint32_t payload_off = 0;
    uint32_t rel = 0;
    uint32_t i;
    if ((size_t)id >= mod->ntypes ||
        mod->types[id].kind != (uint32_t)TY_ENUM) {
        return false;
    }
    td = &mod->types[id];
    if (variant >= td->nvariants || field >= td->variants[variant].nfields) {
        return false;
    }
    if (!layout_enum_variant(mod, id, variant, &payload_off, NULL)) {
        return false;
    }
    for (i = 0; i <= field; i++) {
        TypeLayout fl;
        uint32_t aligned;
        if (!layout_type(mod, td->variants[variant].field_types[i], &fl)) {
            return false;
        }
        aligned = align_up_u32(rel, fl.align);
        if (i == field) {
            if (out_off != NULL) {
                *out_off = payload_off + aligned;
            }
            if (out_fl != NULL) {
                *out_fl = fl;
            }
            return true;
        }
        rel = aligned + fl.size;
    }
    return false;
}

static bool enum_payload_offset(const BcModule *mod, TypeId id,
                                uint32_t variant, uint32_t *out_off) {
    if (!layout_enum_variant(mod, id, variant, out_off, NULL)) {
        return false;
    }
    return true;
}

static bool classify_aggregate(const BcModule *mod, TypeId id, uint32_t base,
                               AbiSig *sig);

static bool classify_leaf(const BcModule *mod, TypeId id, uint32_t off,
                          AbiSig *sig) {
    const BcTypeDef *td;
    TypeLayout tl;
    if (sig->memory || (size_t)id >= mod->ntypes) {
        return true;
    }
    if (!layout_type(mod, id, &tl)) {
        return false;
    }
    if (tl.size == 0) {
        return true;
    }
    td = &mod->types[id];
    if (td->kind == (uint32_t)TY_STRUCT || td->kind == (uint32_t)TY_ENUM) {
        if (layout_type_is_recursive(mod, id)) {
            uint32_t idx = off / 8u;
            if (idx >= 2u) {
                sig->memory = true;
                return true;
            }
            merge_class(&sig->cls[idx], ABI_INT);
            return true;
        }
        return classify_aggregate(mod, id, off, sig);
    }
    if (td->kind == (uint32_t)TY_ARRAY) {
        uint32_t i;
        TypeLayout el;
        if (!layout_type(mod, td->base, &el) || el.size == 0) {
            return false;
        }
        for (i = 0; i < td->array_len; i++) {
            if (!classify_leaf(mod, td->base, off + i * el.size, sig)) {
                return false;
            }
        }
        return true;
    }
    if (td->kind == (uint32_t)TY_STR) {
        uint32_t i0 = off / 8u;
        uint32_t i1 = (off + 8u) / 8u;
        if (i0 >= 2u || i1 >= 2u) {
            sig->memory = true;
            return true;
        }
        merge_class(&sig->cls[i0], ABI_INT);
        merge_class(&sig->cls[i1], ABI_INT);
        return true;
    }
    if (td->kind == (uint32_t)TY_FN) {
        uint32_t i0 = off / 8u;
        uint32_t i1 = (off + 8u) / 8u;
        if (i0 >= 2u || i1 >= 2u) {
            sig->memory = true;
            return true;
        }
        merge_class(&sig->cls[i0], ABI_INT);
        merge_class(&sig->cls[i1], ABI_INT);
        return true;
    }
    if (td->kind == (uint32_t)TY_SLICE_SHARED ||
        td->kind == (uint32_t)TY_SLICE_MUT) {
        uint32_t i0 = off / 8u;
        uint32_t i1 = (off + 8u) / 8u;
        if (i0 >= 2u || i1 >= 2u) {
            sig->memory = true;
            return true;
        }
        merge_class(&sig->cls[i0], ABI_INT);
        merge_class(&sig->cls[i1], ABI_INT);
        return true;
    }
    {
        AbiClass c = (td->kind == (uint32_t)TY_F32 ||
                    td->kind == (uint32_t)TY_F64) ? ABI_FP : ABI_INT;
        uint32_t idx = off / 8u;
        if (idx >= 2u) {
            sig->memory = true;
            return true;
        }
        merge_class(&sig->cls[idx], c);
    }
    return true;
}

static bool classify_aggregate(const BcModule *mod, TypeId id, uint32_t base,
                               AbiSig *sig) {
    const BcTypeDef *td = &mod->types[id];
    if (td->kind == (uint32_t)TY_STRUCT) {
        uint32_t i;
        for (i = 0; i < td->nfields; i++) {
            uint32_t foff = 0;
            TypeLayout fl;
            if (!layout_struct_field(mod, id, i, &foff, &fl)) {
                return false;
            }
            if (!classify_leaf(mod, td->field_types[i], base + foff, sig)) {
                return false;
            }
        }
        return true;
    }
    if (td->kind == (uint32_t)TY_ENUM) {
        uint32_t payload_off = 0;
        uint32_t v;
        uint32_t tag_idx = base / 8u;
        if (tag_idx >= 2u) {
            sig->memory = true;
            return true;
        }
        merge_class(&sig->cls[tag_idx], ABI_INT);
        if (!enum_payload_offset(mod, id, 0, &payload_off)) {
            /* Payload offset is independent of variant when variants exist. */
            payload_off = 8u;
        }
        for (v = 0; v < td->nvariants; v++) {
            uint32_t f;
            for (f = 0; f < td->variants[v].nfields; f++) {
                uint32_t foff = 0;
                TypeLayout fl;
                if (!enum_field_offset(mod, id, v, f, &foff, &fl)) {
                    return false;
                }
                if (!classify_leaf(mod, td->variants[v].field_types[f],
                                   base + foff, sig)) {
                    return false;
                }
            }
        }
        return true;
    }
    if (td->kind == (uint32_t)TY_ARRAY) {
        TypeLayout el;
        uint32_t i;
        if (!layout_type(mod, td->base, &el) || el.size == 0) {
            return false;
        }
        for (i = 0; i < td->array_len; i++) {
            if (!classify_leaf(mod, td->base, base + i * el.size, sig)) {
                return false;
            }
        }
        return true;
    }
    return true;
}

/* Count the leaves of a homogeneous floating-point aggregate. Returns false
 * when id contains anything but one kind of float. */
static bool hfa_scan(const BcModule *mod, TypeId id, TypeKind *elem,
                     uint32_t *count) {
    const BcTypeDef *td;
    TypeKind k;
    uint32_t i;
    if ((size_t)id >= mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    k = (TypeKind)td->kind;
    if (k == TY_F32 || k == TY_F64) {
        if (*count > 0u && *elem != k) {
            return false;
        }
        *elem = k;
        (*count)++;
        return *count <= ABI_MAX_CHUNKS;
    }
    if (k == TY_ARRAY) {
        for (i = 0; i < td->array_len; i++) {
            if (!hfa_scan(mod, td->base, elem, count)) {
                return false;
            }
        }
        return true;
    }
    if (k != TY_STRUCT || layout_type_is_recursive(mod, id)) {
        return false;
    }
    for (i = 0; i < td->nfields; i++) {
        if (!hfa_scan(mod, td->field_types[i], elem, count)) {
            return false;
        }
    }
    return true;
}

bool abi_type_sig(const BcModule *mod, bool arm64, TypeId id, AbiSig *out) {
    TypeLayout tl;
    memset(out, 0, sizeof(*out));
    out->stride = 8u;
    if (id == TID_VOID || (size_t)id >= mod->ntypes) {
        out->size = 0;
        out->align = 1;
        out->memory = false;
        out->nclass = 0;
        return true;
    }
    if (!layout_type(mod, id, &tl)) {
        return false;
    }
    out->size = tl.size;
    out->align = tl.align;
    if (tl.size == 0) {
        return true;
    }
    if (is_aggregate_kind(mod, id)) {
        if (layout_type_is_recursive(mod, id)) {
            out->nclass = 1;
            out->cls[0] = ABI_INT;
            return true;
        }
        if (arm64) {
            TypeKind elem = TY_F64;
            uint32_t count = 0;
            if (hfa_scan(mod, id, &elem, &count) && count > 0u) {
                out->stride = elem == TY_F32 ? 4u : 8u;
                out->nclass = (int)count;
                while (count > 0u) {
                    out->cls[--count] = ABI_FP;
                }
                return true;
            }
        }
        if (tl.size > 16u) {
            out->memory = true;
            out->nclass = 0;
            return true;
        }
        out->nclass = (int)((tl.size + 7u) / 8u);
        /* AAPCS64 passes every other small composite in integer registers. */
        if (!arm64 && !classify_aggregate(mod, id, 0, out)) {
            return false;
        }
        {
            int k;
            for (k = 0; k < out->nclass; k++) {
                if (out->cls[k] == ABI_NONE) {
                    out->cls[k] = ABI_INT;
                }
            }
        }
        return true;
    }
    if (tl.size > 16u) {
        out->memory = true;
        return true;
    }
    if (tl.size <= 8u) {
        out->nclass = 1;
    } else {
        out->nclass = 2;
    }
    {
        TypeKind k = (TypeKind)mod->types[id].kind;
        if (k == TY_F32 || k == TY_F64) {
            out->cls[0] = ABI_FP;
        } else if (k == TY_STR || k == TY_SLICE_SHARED ||
                   k == TY_SLICE_MUT) {
            out->cls[0] = ABI_INT;
            out->cls[1] = ABI_INT;
        } else {
            out->cls[0] = ABI_INT;
            if (out->nclass == 2) {
                out->cls[1] = ABI_INT;
            }
        }
    }
    return true;
}

uint32_t abi_chunk_size(const AbiSig *sig, int idx) {
    uint32_t off = (uint32_t)idx * sig->stride;
    uint32_t rem;
    if (off >= sig->size) {
        return 0;
    }
    rem = sig->size - off;
    return rem < sig->stride ? rem : sig->stride;
}

static const uint8_t x64_int_args[6] = { 7, 6, 2, 1, 8, 9 };

AbiCursor abi_begin(bool arm64, bool hidden_result) {
    AbiCursor cur;
    memset(&cur, 0, sizeof(cur));
    cur.arm64 = arm64;
    if (hidden_result && !arm64) {
        cur.int_used = 1u;
    }
    return cur;
}

AbiPlace abi_place_arg(AbiCursor *cur, const AbiSig *sig) {
    AbiPlace pl;
    uint32_t max_int = cur->arm64 ? 8u : 6u;
    uint32_t need_int = 0;
    uint32_t need_fp = 0;
    uint32_t stack_size = align_up_u32(sig->size, 8u);
    int k;
    memset(&pl, 0, sizeof(pl));
    for (k = 0; k < sig->nclass; k++) {
        if (sig->cls[k] == ABI_FP) {
            need_fp++;
        } else {
            need_int++;
        }
    }
    pl.is_stack = sig->memory;
    if (sig->memory && cur->arm64) {
        pl.by_ref = true;
        pl.is_stack = false;
        need_int = 1u;
        stack_size = 8u;
    }
    if (cur->int_used + need_int > max_int || cur->fp_used + need_fp > 8u) {
        pl.is_stack = true;
        if (cur->arm64) {
            /* Once an argument overflows, its register class is closed. */
            if (need_fp > 0u) {
                cur->fp_used = 8u;
            } else {
                cur->int_used = max_int;
            }
        }
    }
    if (pl.is_stack) {
        pl.stack_off = cur->stack_bytes;
        cur->stack_bytes += stack_size;
        return pl;
    }
    for (k = 0; k < (pl.by_ref ? 1 : sig->nclass); k++) {
        if (!pl.by_ref && sig->cls[k] == ABI_FP) {
            pl.regs[k] = (uint8_t)cur->fp_used++;
        } else {
            uint32_t n = cur->int_used++;
            pl.regs[k] = cur->arm64 ? (uint8_t)n : x64_int_args[n];
        }
    }
    return pl;
}
