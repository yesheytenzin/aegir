#include "ir/layout.h"

#include <stdlib.h>
#include <string.h>

static bool align_up(uint64_t value, uint64_t align, uint64_t *out) {
    uint64_t rem;
    if (align == 0) {
        return false;
    }
    rem = value % align;
    if (rem == 0) {
        *out = value;
        return true;
    }
    if (value > UINT64_MAX - (align - rem)) {
        return false;
    }
    *out = value + (align - rem);
    return true;
}

static bool agg_reaches_target(const BcModule *mod, TypeId from,
                               TypeId target, uint8_t *seen) {
    const BcTypeDef *td;
    uint32_t i;
    if ((size_t)from >= (size_t)mod->ntypes || seen[from] != 0u) {
        return false;
    }
    seen[from] = 1u;
    td = &mod->types[from];
    if (td->kind == (uint32_t)TY_STRUCT) {
        if (td->nfields > 0 && td->field_types == NULL) {
            return false;
        }
        for (i = 0; i < td->nfields; i++) {
            TypeId ft = td->field_types[i];
            if (ft == target) {
                return true;
            }
            if ((size_t)ft < (size_t)mod->ntypes &&
                (mod->types[ft].kind == (uint32_t)TY_STRUCT ||
                 mod->types[ft].kind == (uint32_t)TY_ENUM) &&
                agg_reaches_target(mod, ft, target, seen)) {
                return true;
            }
        }
    } else if (td->kind == (uint32_t)TY_ENUM) {
        if (td->nvariants > 0 && td->variants == NULL) {
            return false;
        }
        for (i = 0; i < td->nvariants; i++) {
            const BcVariantDef *vd = &td->variants[i];
            uint32_t j;
            if (vd->nfields > 0 && vd->field_types == NULL) {
                return false;
            }
            for (j = 0; j < vd->nfields; j++) {
                TypeId ft = vd->field_types[j];
                if (ft == target) {
                    return true;
                }
                if ((size_t)ft < (size_t)mod->ntypes &&
                    (mod->types[ft].kind == (uint32_t)TY_STRUCT ||
                     mod->types[ft].kind == (uint32_t)TY_ENUM) &&
                    agg_reaches_target(mod, ft, target, seen)) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool layout_type_is_recursive(const BcModule *mod, TypeId id) {
    uint8_t *seen;
    bool out;
    if (mod == NULL || (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    if (mod->types[id].kind != (uint32_t)TY_STRUCT &&
        mod->types[id].kind != (uint32_t)TY_ENUM) {
        return false;
    }
    seen = (uint8_t *)calloc((size_t)mod->ntypes == 0 ? 1u
                                                   : (size_t)mod->ntypes,
                             sizeof(uint8_t));
    if (seen == NULL) {
        return false;
    }
    out = agg_reaches_target(mod, id, id, seen);
    free(seen);
    return out;
}

static bool layout_body_struct(const BcModule *mod, const BcTypeDef *td,
                               TypeLayout *out) {
    uint64_t off = 0;
    uint64_t max_align = 1;
    uint32_t i;
    for (i = 0; i < td->nfields; i++) {
        TypeLayout fl;
        uint64_t aligned;
        if (!layout_type(mod, td->field_types[i], &fl)) {
            return false;
        }
        if (!align_up(off, fl.align, &aligned)) {
            return false;
        }
        if (aligned > UINT64_MAX - fl.size) {
            return false;
        }
        off = aligned + fl.size;
        if (fl.align > max_align) {
            max_align = fl.align;
        }
    }
    {
        uint64_t total;
        if (!align_up(off, max_align, &total) || total > UINT32_MAX) {
            return false;
        }
        out->size = (uint32_t)total;
        out->align = (uint32_t)max_align;
    }
    return true;
}

static bool layout_body_enum(const BcModule *mod, const BcTypeDef *td,
                             TypeLayout *out) {
    uint64_t union_size = 0;
    uint64_t union_align = 1;
    uint64_t payload_off;
    uint64_t total;
    uint32_t i;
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
            if (!align_up(voff, fl.align, &aligned) ||
                aligned > UINT64_MAX - fl.size) {
                return false;
            }
            voff = aligned + fl.size;
            if (fl.align > valign) {
                valign = fl.align;
            }
        }
        if (!align_up(voff, valign, &vsize)) {
            return false;
        }
        if (vsize > union_size) {
            union_size = vsize;
        }
        if (valign > union_align) {
            union_align = valign;
        }
    }
    if (!align_up(4u, union_align, &payload_off) ||
        payload_off > UINT64_MAX - union_size) {
        return false;
    }
    {
        uint64_t struct_align = union_align > 4u ? union_align : 4u;
        if (!align_up(payload_off + union_size, struct_align, &total) ||
            total > UINT32_MAX) {
            return false;
        }
        out->size = (uint32_t)total;
        out->align = (uint32_t)struct_align;
    }
    return true;
}

bool layout_aggregate_body(const BcModule *mod, TypeId id, TypeLayout *out) {
    const BcTypeDef *td;
    if (mod == NULL || out == NULL || (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    if (td->kind == (uint32_t)TY_STRUCT) {
        return layout_body_struct(mod, td, out);
    }
    if (td->kind == (uint32_t)TY_ENUM) {
        return layout_body_enum(mod, td, out);
    }
    return false;
}

bool layout_type(const BcModule *mod, TypeId id, TypeLayout *out) {
    const BcTypeDef *td;
    if (mod == NULL || out == NULL || (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    if (td->kind == (uint32_t)TY_STRUCT ||
        td->kind == (uint32_t)TY_ENUM) {
        if (layout_type_is_recursive(mod, id)) {
            out->size = AEGIR_LAYOUT_PTR_SIZE;
            out->align = AEGIR_LAYOUT_PTR_SIZE;
            return true;
        }
        return layout_aggregate_body(mod, id, out);
    }
    switch ((TypeKind)td->kind) {
    case TY_VOID:
        out->size = 0;
        out->align = 1;
        return true;
    case TY_BOOL:
        out->size = AEGIR_LAYOUT_BOOL_SIZE;
        out->align = AEGIR_LAYOUT_BOOL_ALIGN;
        return true;
    case TY_I32:
    case TY_U32:
        out->size = AEGIR_LAYOUT_I32_SIZE;
        out->align = AEGIR_LAYOUT_I32_ALIGN;
        return true;
    case TY_F32:
        out->size = AEGIR_LAYOUT_F32_SIZE;
        out->align = AEGIR_LAYOUT_F32_ALIGN;
        return true;
    case TY_I64:
    case TY_U64:
        out->size = AEGIR_LAYOUT_I64_SIZE;
        out->align = AEGIR_LAYOUT_I64_ALIGN;
        return true;
    case TY_F64:
        out->size = AEGIR_LAYOUT_F64_SIZE;
        out->align = AEGIR_LAYOUT_F64_ALIGN;
        return true;
    case TY_STR:
        out->size = AEGIR_LAYOUT_STR_SIZE;
        out->align = AEGIR_LAYOUT_STR_ALIGN;
        return true;
    case TY_CHAN:
    case TY_MUTEX:
    case TY_ATOMIC:
    case TY_THREAD:
    case TY_BUF:
    case TY_REF_SHARED:
    case TY_REF_MUT:
    case TY_PTR:
    case TY_PTR_MUT:
    case TY_FN_PTR:
        out->size = AEGIR_LAYOUT_PTR_SIZE;
        out->align = AEGIR_LAYOUT_PTR_SIZE;
        return true;
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
        out->size = AEGIR_LAYOUT_PTR_SIZE * 2u;
        out->align = AEGIR_LAYOUT_PTR_SIZE;
        return true;
    case TY_CTOR:
        out->size = 0;
        out->align = 1;
        return true;
    case TY_FN:
        out->size = AEGIR_LAYOUT_PTR_SIZE * 2u;
        out->align = AEGIR_LAYOUT_PTR_SIZE;
        return true;
    case TY_ARRAY: {
        TypeLayout el;
        uint64_t total;
        if (td->array_len == 0 ||
            !layout_type(mod, td->base, &el) ||
            el.size == 0) {
            return false;
        }
        total = (uint64_t)el.size * (uint64_t)td->array_len;
        if (total > UINT32_MAX) {
            return false;
        }
        out->size = (uint32_t)total;
        out->align = el.align;
        return true;
    }
    case TY_STRUCT:
    case TY_ENUM:
        return false;
    }
    return false;
}


bool layout_validate_recursive_aggregates(const BcModule *mod,
                                          const char **err) {
    uint8_t *inhabited;
    uint32_t i;
    bool changed = true;
    uint32_t iter;
    if (mod == NULL) {
        if (err != NULL) {
            *err = "missing module";
        }
        return false;
    }
    if (mod->ntypes == 0) {
        return true;
    }
    if (mod->types == NULL) {
        if (err != NULL) {
            *err = "missing type table";
        }
        return false;
    }
    inhabited = (uint8_t *)calloc(mod->ntypes, sizeof(uint8_t));
    if (inhabited == NULL) {
        if (err != NULL) {
            *err = "out of memory validating aggregate cycles";
        }
        return false;
    }
    for (i = 0; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        if (td->kind == (uint32_t)TY_STRUCT ||
            td->kind == (uint32_t)TY_ENUM) {
            inhabited[i] = 0u;
        } else if (td->kind == (uint32_t)TY_ARRAY) {
            inhabited[i] = 1u;
        } else {
            TypeKind k = (TypeKind)td->kind;
            inhabited[i] = typekind_is_copy_value(k) ||
                           k == TY_REF_SHARED || k == TY_REF_MUT ||
                           k == TY_FN;
        }
    }
    for (iter = 0; iter <= mod->ntypes && changed; iter++) {
        changed = false;
        for (i = 0; i < mod->ntypes; i++) {
            const BcTypeDef *td = &mod->types[i];
            if (inhabited[i] != 0u) {
                continue;
            }
            if (td->kind == (uint32_t)TY_STRUCT) {
                uint32_t j;
                bool all = true;
                if (td->nfields > 0 && td->field_types == NULL) {
                    continue;
                }
                for (j = 0; j < td->nfields; j++) {
                    TypeId ft = td->field_types[j];
                    if ((size_t)ft >= (size_t)mod->ntypes ||
                        inhabited[ft] == 0u) {
                        all = false;
                        break;
                    }
                }
                if (all) {
                    inhabited[i] = 1u;
                    changed = true;
                }
            } else if (td->kind == (uint32_t)TY_ENUM) {
                bool any = false;
                uint32_t v;
                if (td->nvariants > 0 && td->variants == NULL) {
                    continue;
                }
                for (v = 0; v < td->nvariants && !any; v++) {
                    const BcVariantDef *vd = &td->variants[v];
                    uint32_t j;
                    bool all = true;
                    if (vd->nfields > 0 && vd->field_types == NULL) {
                        continue;
                    }
                    for (j = 0; j < vd->nfields; j++) {
                        TypeId pt = vd->field_types[j];
                        if ((size_t)pt >= (size_t)mod->ntypes ||
                            inhabited[pt] == 0u) {
                            all = false;
                            break;
                        }
                    }
                    if (all) {
                        any = true;
                    }
                }
                if (any) {
                    inhabited[i] = 1u;
                    changed = true;
                }
            }
        }
    }
    for (i = 0; i < mod->ntypes; i++) {
        if (inhabited[i] != 0u) {
            continue;
        }
        if (mod->types[i].kind != (uint32_t)TY_STRUCT &&
            mod->types[i].kind != (uint32_t)TY_ENUM) {
            continue;
        }
        if (layout_type_is_recursive(mod, (TypeId)i)) {
            free(inhabited);
            if (err != NULL) {
                *err = "uninhabited recursive aggregate type";
            }
            return false;
        }
    }
    free(inhabited);
    return true;
}

bool layout_struct_field(const BcModule *mod, TypeId id, uint32_t field,
                         uint32_t *out_offset, TypeLayout *out_type) {
    const BcTypeDef *td;
    uint64_t off = 0;
    uint32_t i;
    if (mod == NULL || (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    if ((TypeKind)td->kind != TY_STRUCT || field >= td->nfields) {
        return false;
    }
    for (i = 0; i <= field; i++) {
        TypeLayout fl;
        uint64_t aligned;
        if (!layout_type(mod, td->field_types[i], &fl) ||
            !align_up(off, fl.align, &aligned)) {
            return false;
        }
        if (i == field) {
            if (out_offset != NULL) {
                *out_offset = (uint32_t)aligned;
            }
            if (out_type != NULL) {
                *out_type = fl;
            }
            return true;
        }
        off = aligned + fl.size;
    }
    return false;
}

bool layout_enum_variant(const BcModule *mod, TypeId id, uint32_t variant,
                         uint32_t *out_offset, TypeLayout *out_payload) {
    const BcTypeDef *td;
    uint64_t union_align = 1;
    uint32_t i;
    if (mod == NULL || (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    if ((TypeKind)td->kind != TY_ENUM || variant >= td->nvariants) {
        return false;
    }
    for (i = 0; i < td->nvariants; i++) {
        const BcVariantDef *vd = &td->variants[i];
        uint32_t j;
        for (j = 0; j < vd->nfields; j++) {
            TypeLayout fl;
            if (!layout_type(mod, vd->field_types[j], &fl)) {
                return false;
            }
            if (fl.align > union_align) {
                union_align = fl.align;
            }
        }
    }
    {
        uint64_t off;
        if (!align_up(4u, union_align, &off)) {
            return false;
        }
        if (out_offset != NULL) {
            *out_offset = (uint32_t)off;
        }
    }
    if (out_payload != NULL) {
        const BcVariantDef *vd = &td->variants[variant];
        uint64_t voff = 0;
        uint64_t valign = 1;
        uint32_t j;
        if (vd->nfields == 0) {
            out_payload->size = 1;
            out_payload->align = 1;
            return true;
        }
        for (j = 0; j < vd->nfields; j++) {
            TypeLayout fl;
            uint64_t aligned;
            if (!layout_type(mod, vd->field_types[j], &fl) ||
                !align_up(voff, fl.align, &aligned)) {
                return false;
            }
            voff = aligned + fl.size;
            if (fl.align > valign) {
                valign = fl.align;
            }
        }
        {
            uint64_t vsize;
            if (!align_up(voff, valign, &vsize)) {
                return false;
            }
            out_payload->size = (uint32_t)vsize;
            out_payload->align = (uint32_t)valign;
        }
    }
    return true;
}
