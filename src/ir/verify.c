#include "ir/bytecode.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/format.h"
#include "common/util.h"
#include "ir/analyze.h"
#include "ir/builtins.h"
#include "ir/layout.h"
#include "sema/sema.h"

typedef struct VNode {
    int32_t next;
    uint32_t depth;
    TypeId type;
} VNode;

typedef struct Verifier {
    const BcModule *mod;
    const BcFunction *fn;
    VNode *nodes;
    uint32_t node_cap;
    uint32_t node_used;
} Verifier;

static bool vfail(const char **err, const char *msg) {
    *err = msg;
    return false;
}

static bool is_error_enum_type(const BcModule *mod, TypeId id) {
    const BcTypeDef *td;
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[id];
    return td->kind == (uint32_t)TY_ENUM && td->nvariants == 2u &&
           td->variants[0].nfields == 1u &&
           td->variants[0].field_types[0] == (TypeId)TID_STR &&
           td->variants[1].nfields == 1u &&
           td->variants[1].field_types[0] == (TypeId)TID_I64;
}

static bool validate_globals(const BcModule *mod, const char **err) {
    uint32_t i;
    if (mod->nglobals > 0 && mod->globals == NULL) {
        return vfail(err, "missing global table");
    }
    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeKind k;
        if ((size_t)g->type >= (size_t)mod->ntypes) {
            return vfail(err, "global type out of range");
        }
        k = (TypeKind)mod->types[g->type].kind;
        if (k == TY_VOID || k == TY_THREAD || k == TY_BUF) {
            return vfail(err, "invalid global type");
        }
        if ((k == TY_REF_SHARED || k == TY_REF_MUT) &&
            (mod->types[g->type].base == (TypeId)TID_VOID ||
             mod->types[g->type].base >= mod->ntypes)) {
            return vfail(err, "invalid reference global type");
        }
        if ((g->flags & ~(BC_GLOBAL_ATOMIC | BC_GLOBAL_STATIC |
                          BC_GLOBAL_DROP | BC_GLOBAL_TLS)) != 0) {
            return vfail(err, "invalid global flags");
        }
        if ((g->flags & BC_GLOBAL_TLS) != 0 &&
            ((g->flags & BC_GLOBAL_STATIC) == 0 ||
             (g->flags & (BC_GLOBAL_ATOMIC | BC_GLOBAL_DROP)) != 0 ||
             !(k == TY_BOOL || typekind_is_integer(k)))) {
            return vfail(err, "invalid global record");
        }
        if (((g->flags & BC_GLOBAL_ATOMIC) != 0 &&
             !(k == TY_BOOL || typekind_is_integer(k) ||
               typekind_is_float(k))) ||
            ((g->flags & BC_GLOBAL_STATIC) != 0 &&
             !(k == TY_BOOL || typekind_is_integer(k))) ||
            ((g->flags & BC_GLOBAL_STATIC) == 0 && g->init_bits != 0) ||
            ((g->flags & BC_GLOBAL_DROP) != 0 &&
             k != TY_STRUCT && k != TY_ENUM && k != TY_ARRAY &&
             k != TY_STR)) {
            return vfail(err, "invalid global record");
        }
        if ((k == TY_BOOL && g->init_bits > 1u) ||
            ((k == TY_I32 || k == TY_U32) &&
             g->init_bits > UINT32_MAX)) {
            return vfail(err, "global initializer out of range");
        }
    }
    return true;
}

static int64_t bits_to_i64(uint64_t u) {
    int64_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

/* New integer bitwise/shift opcodes are appended after the checked arithmetic
 * range; map them here so the stack-typing switch stays explicit. */
static TypeId bitwise_op_type(BcOp op, bool *is_unary) {
    *is_unary = false;
    switch (op) {
    case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
    case BC_SHL_I32: case BC_SHR_I32:
        return TID_I32;
    case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
    case BC_SHL_I64: case BC_SHR_I64:
        return TID_I64;
    case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
    case BC_SHL_U32: case BC_SHR_U32:
        return TID_U32;
    case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64:
    case BC_SHL_U64: case BC_SHR_U64:
        return TID_U64;
    case BC_BITNOT_I32: *is_unary = true; return TID_I32;
    case BC_BITNOT_I64: *is_unary = true; return TID_I64;
    case BC_BITNOT_U32: *is_unary = true; return TID_U32;
    case BC_BITNOT_U64: *is_unary = true; return TID_U64;
    default:
        return TID_INVALID;
    }
}

static const BcTypeDef *bc_type(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return NULL;
    }
    return &mod->types[id];
}

static bool v_push(Verifier *v, int32_t *head, TypeId t) {
    VNode *n;
    if (v->node_used >= v->node_cap) {
        return false;
    }
    n = &v->nodes[v->node_used];
    n->next = *head;
    n->depth = (*head < 0) ? 1u : (v->nodes[*head].depth + 1u);
    n->type = t;
    *head = (int32_t)v->node_used;
    v->node_used++;
    return true;
}

static bool v_pop_expect(Verifier *v, int32_t *head, TypeId expect,
                         const char **err) {
    VNode *n;
    if (*head < 0) {
        return vfail(err, "stack underflow");
    }
    n = &v->nodes[*head];
    if (n->type != expect) {
        return vfail(err, "operand type mismatch");
    }
    *head = n->next;
    return true;
}

static bool v_pop_any(Verifier *v, int32_t *head, const char **err) {
    if (*head < 0) {
        return vfail(err, "stack underflow");
    }
    *head = v->nodes[*head].next;
    return true;
}

static bool v_top_type(const Verifier *v, int32_t head, TypeId *out) {
    if (head < 0) {
        return false;
    }
    *out = v->nodes[head].type;
    return true;
}

static bool verify_chan_payload(const BcModule *mod, TypeId h, TypeId *out) {
    if ((size_t)h >= (size_t)mod->ntypes) {
        return false;
    }
    if (h != TID_CHAN &&
        mod->types[h].kind != (uint32_t)TY_CHAN) {
        return false;
    }
    *out = bc_handle_payload(mod, h);
    return *out != TID_INVALID;
}

static bool is_scalar_copy_id(TypeId tid) {
    return tid >= (TypeId)TID_BOOL && tid <= (TypeId)TID_STR;
}

static bool type_id_valid(const BcModule *mod, TypeId id) {
    return (size_t)id < (size_t)mod->ntypes;
}

static TypeKind type_kind_of(const BcModule *mod, TypeId id) {
    const BcTypeDef *td = bc_type(mod, id);
    if (td == NULL) {
        return TY_VOID;
    }
    return (TypeKind)td->kind;
}

static bool is_aggregate_field_type(const BcModule *mod, TypeId id) {
    TypeKind k;
    if (!type_id_valid(mod, id)) {
        return false;
    }
    k = type_kind_of(mod, id);
    if (k == TY_VOID || k == TY_THREAD) {
        return false;
    }
    return true;
}
static bool is_array_elem_type(const BcModule *mod, TypeId id) {
    TypeKind k = type_kind_of(mod, id);
    if (is_scalar_copy_id(id)) {
        return true;
    }
    return k == TY_REF_SHARED || k == TY_REF_MUT;
}

static bool type_valid_value(const BcModule *mod, TypeId id, bool allow_ref) {
    const BcTypeDef *td;
    if (!type_id_valid(mod, id)) {
        return false;
    }
    td = &mod->types[id];
    if (td->kind == (uint32_t)TY_VOID) {
        return false;
    }
    if (td->kind == (uint32_t)TY_FN) {
        uint32_t j;
        TypeKind rk;
        if (!type_id_valid(mod, td->base) || td->nvariants != 0 ||
            td->array_len != 0 ||
            (td->nfields > 0 && td->field_types == NULL)) {
            return false;
        }
        rk = type_kind_of(mod, td->base);
        if (rk != TY_VOID && !type_valid_value(mod, td->base, false)) {
            return false;
        }
        for (j = 0; j < td->nfields; j++) {
            TypeKind pk = type_kind_of(mod, td->field_types[j]);
            if (pk == TY_VOID || !type_valid_value(mod, td->field_types[j],
                                                   false)) {
                return false;
            }
        }
        return true;
    }
    if (td->kind == (uint32_t)TY_REF_SHARED ||
        td->kind == (uint32_t)TY_REF_MUT) {
        if (!allow_ref) {
            return false;
        }
        if (!type_id_valid(mod, td->base)) {
            return false;
        }
        if (td->base == (TypeId)TID_VOID) {
            return false;
        }
        {
            TypeKind bk = type_kind_of(mod, td->base);
            if (bk == TY_VOID || bk == TY_REF_SHARED ||
                bk == TY_REF_MUT || bk == TY_SLICE_SHARED ||
                bk == TY_SLICE_MUT || bk == TY_PTR || bk == TY_PTR_MUT) {
                return false;
            }
        }
        return true;
    }
    if (td->kind == (uint32_t)TY_SLICE_SHARED ||
        td->kind == (uint32_t)TY_SLICE_MUT) {
        if (!allow_ref) {
            return false;
        }
        if (!type_id_valid(mod, td->base) ||
            !is_scalar_copy_id(td->base)) {
            return false;
        }
        return true;
    }
    if (td->kind == (uint32_t)TY_PTR || td->kind == (uint32_t)TY_PTR_MUT) {
        TypeKind bk;
        if (!type_id_valid(mod, td->base)) {
            return false;
        }
        bk = type_kind_of(mod, td->base);
        return bk == TY_VOID || is_scalar_copy_id(td->base) ||
               bk == TY_STRUCT;
    }
    if (td->kind == (uint32_t)TY_FN_PTR) {
        return true;
    }
    return td->kind == (uint32_t)TY_BOOL ||
           td->kind == (uint32_t)TY_I32 ||
           td->kind == (uint32_t)TY_I64 ||
           td->kind == (uint32_t)TY_U32 ||
           td->kind == (uint32_t)TY_U64 ||
           td->kind == (uint32_t)TY_F32 ||
           td->kind == (uint32_t)TY_F64 ||
           td->kind == (uint32_t)TY_STR ||
           td->kind == (uint32_t)TY_CHAN ||
           td->kind == (uint32_t)TY_MUTEX ||
           td->kind == (uint32_t)TY_ATOMIC ||
           td->kind == (uint32_t)TY_THREAD ||
           td->kind == (uint32_t)TY_BUF ||
           td->kind == (uint32_t)TY_STRUCT ||
           td->kind == (uint32_t)TY_ENUM ||
           td->kind == (uint32_t)TY_ARRAY ||
           td->kind == (uint32_t)TY_FN;
}

static bool validate_types(const BcModule *mod, const char **err) {
    uint32_t i;
    if (mod->ntypes < AEGIR_BUILTIN_TYPE_COUNT || mod->types == NULL) {
        return vfail(err, "missing builtin type table");
    }
    for (i = 0; i < AEGIR_BUILTIN_TYPE_COUNT; i++) {
        const BcTypeDef *td = &mod->types[i];
        if (td->kind != i || td->base != 0 || td->array_len != 0 ||
            td->nfields != 0 || td->nvariants != 0 ||
            td->field_types != NULL || td->variants != NULL) {
            return vfail(err, "invalid builtin type definition");
        }
    }
    for (i = 0; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        if (td->kind > (uint32_t)TY_FN) {
            return vfail(err, "invalid type kind");
        }
        if (i < AEGIR_BUILTIN_TYPE_COUNT) {
            continue;
        }
        if (td->kind == (uint32_t)TY_CHAN ||
            td->kind == (uint32_t)TY_MUTEX ||
            td->kind == (uint32_t)TY_ATOMIC) {
            TypeKind bk;
            if (td->nfields != 0 || td->nvariants != 0 ||
                td->array_len != 0 || td->field_types != NULL ||
                td->variants != NULL || td->base == 0 ||
                !type_id_valid(mod, td->base)) {
                return vfail(err, "invalid generic handle type definition");
            }
            bk = type_kind_of(mod, td->base);
            if (bk == TY_VOID || bk == TY_THREAD || bk == TY_BUF ||
                bk == TY_REF_SHARED || bk == TY_REF_MUT) {
                return vfail(err, "invalid handle payload type");
            }
            if (td->kind == (uint32_t)TY_ATOMIC &&
                !(bk == TY_BOOL || typekind_is_integer(bk))) {
                return vfail(err, "invalid atomic payload type");
            }
        } else if (td->kind < (uint32_t)TY_STRUCT) {
            return vfail(err, "duplicate builtin type definition");
        } else if (td->kind == (uint32_t)TY_STRUCT) {
            uint32_t j;
            if (td->base != 0 || td->array_len != 0 || td->nfields == 0 ||
                td->nfields > 16 || td->nvariants != 0 ||
                td->variants != NULL || td->field_types == NULL) {
                return vfail(err, "invalid struct type definition");
            }
            for (j = 0; j < td->nfields; j++) {
                if (!is_aggregate_field_type(mod, td->field_types[j])) {
                    return vfail(err, "invalid struct field type");
                }
            }
        } else if (td->kind == (uint32_t)TY_ENUM) {
            uint32_t j;
            if (td->base != 0 || td->array_len != 0 || td->nfields != 0 ||
                td->field_types != NULL || td->nvariants == 0 ||
                td->nvariants > 64 || td->variants == NULL) {
                return vfail(err, "invalid enum type definition");
            }
            for (j = 0; j < td->nvariants; j++) {
                const BcVariantDef *vd = &td->variants[j];
                uint32_t k;
                if (vd->nfields > 16 ||
                    (vd->nfields > 0 && vd->field_types == NULL)) {
                    return vfail(err, "invalid enum variant definition");
                }
                for (k = 0; k < vd->nfields; k++) {
                    if (!is_aggregate_field_type(mod, vd->field_types[k])) {
                        return vfail(err, "invalid enum payload type");
                    }
                }
            }
        } else if (td->kind == (uint32_t)TY_ARRAY) {
            if (td->nfields != 0 || td->nvariants != 0 ||
                td->field_types != NULL || td->variants != NULL ||
                td->array_len == 0 || td->array_len > AEGIR_MAX_ARRAY_LEN ||
                !type_id_valid(mod, td->base)) {
                return vfail(err, "invalid array type definition");
            }
            if (!is_array_elem_type(mod, td->base)) {
                return vfail(err, "invalid array element type");
            }
        } else if (td->kind == (uint32_t)TY_REF_SHARED ||
                   td->kind == (uint32_t)TY_REF_MUT) {
            TypeKind bk;
            if (td->nfields != 0 || td->nvariants != 0 ||
                td->array_len != 0 || td->field_types != NULL ||
                td->variants != NULL) {
                return vfail(err, "invalid reference type definition");
            }
            if (!type_id_valid(mod, td->base)) {
                return vfail(err, "invalid reference base type");
            }
            bk = type_kind_of(mod, td->base);
            if (bk == TY_VOID || bk == TY_REF_SHARED || bk == TY_REF_MUT ||
                bk == TY_SLICE_SHARED || bk == TY_SLICE_MUT ||
                bk == TY_PTR || bk == TY_PTR_MUT) {
                return vfail(err, "invalid reference base type");
            }
        } else if (td->kind == (uint32_t)TY_SLICE_SHARED ||
                   td->kind == (uint32_t)TY_SLICE_MUT) {
            if (td->nfields != 0 || td->nvariants != 0 ||
                td->array_len != 0 || td->field_types != NULL ||
                td->variants != NULL || !type_id_valid(mod, td->base) ||
                !is_scalar_copy_id(td->base)) {
                return vfail(err, "invalid slice type definition");
            }
        } else if (td->kind == (uint32_t)TY_PTR ||
                   td->kind == (uint32_t)TY_PTR_MUT) {
            TypeKind bk;
            if (td->nfields != 0 || td->nvariants != 0 ||
                td->array_len != 0 || td->field_types != NULL ||
                td->variants != NULL || !type_id_valid(mod, td->base)) {
                return vfail(err, "invalid pointer type definition");
            }
            bk = type_kind_of(mod, td->base);
            if (td->base != (TypeId)TID_VOID && !is_scalar_copy_id(td->base) &&
                bk != TY_STRUCT) {
                return vfail(err, "invalid pointer type definition");
            }
        } else if (td->kind == (uint32_t)TY_CTOR) {
            if (td->base != 0 || td->nvariants != 0 || td->nfields > 8u ||
                td->field_types != NULL || td->variants != NULL) {
                return vfail(err, "invalid type constructor definition");
            }
        } else if (td->kind == (uint32_t)TY_FN_PTR) {
            uint32_t j;
            if (td->nvariants != 0 || td->array_len != 0 ||
                td->variants != NULL || td->nfields > 16u ||
                (td->nfields > 0 && td->field_types == NULL) ||
                !type_id_valid(mod, td->base)) {
                return vfail(err, "invalid function pointer type definition");
            }
            if (td->base != (TypeId)TID_VOID &&
                !type_valid_value(mod, td->base, true)) {
                return vfail(err, "invalid function pointer return type");
            }
            for (j = 0; j < td->nfields; j++) {
                TypeId pt = td->field_types[j];
                if (!type_valid_value(mod, pt, true) ||
                    type_kind_of(mod, pt) == TY_VOID) {
                    return vfail(err, "invalid function pointer parameter type");
                }
            }
        } else if (td->kind == (uint32_t)TY_FN) {
            uint32_t j;
            TypeKind rk;
            if (td->array_len != 0 || td->nvariants != 0 ||
                td->variants != NULL || !type_id_valid(mod, td->base) ||
                td->nfields > AEGIR_MAX_PARAMS ||
                (td->nfields > 0 && td->field_types == NULL)) {
                return vfail(err, "invalid function type definition");
            }
            rk = type_kind_of(mod, td->base);
            if (rk != TY_VOID && !type_valid_value(mod, td->base, false)) {
                return vfail(err, "invalid function return type");
            }
            for (j = 0; j < td->nfields; j++) {
                if (!type_valid_value(mod, td->field_types[j], false) ||
                    type_kind_of(mod, td->field_types[j]) == TY_VOID) {
                    return vfail(err, "invalid function parameter type");
                }
            }
        } else {
            return vfail(err, "invalid type kind");
        }
    }
    return layout_validate_recursive_aggregates(mod, err);
}

static bool is_ffi_safe_id_depth(const BcModule *mod, TypeId id,
                                 uint8_t *visiting) {
    TypeKind k;
    const BcTypeDef *td;
    uint32_t j;
    if (id == TID_INVALID || (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    td = bc_type(mod, id);
    if (td == NULL) {
        return false;
    }
    k = (TypeKind)td->kind;
    if (k == TY_BOOL || typekind_is_integer(k) || typekind_is_float(k) ||
        k == TY_STR) {
        return true;
    }
    if (k == TY_SLICE_SHARED || k == TY_SLICE_MUT) {
        return true;
    }
    if (k == TY_PTR || k == TY_PTR_MUT || k == TY_REF_SHARED ||
        k == TY_REF_MUT) {
        TypeKind bk;
        if (!type_id_valid(mod, td->base)) {
            return false;
        }
        if (td->base == (TypeId)TID_VOID) {
            return k == TY_PTR || k == TY_PTR_MUT;
        }
        bk = type_kind_of(mod, td->base);
        if (bk == TY_BOOL || typekind_is_integer(bk) ||
            typekind_is_float(bk) || bk == TY_STR) {
            return true;
        }
        if (bk == TY_STRUCT) {
            if (visiting[td->base] != 0u) {
                return true;
            }
            return is_ffi_safe_id_depth(mod, td->base, visiting);
        }
        return false;
    }
    if (k == TY_FN_PTR) {
        if ((td->nfields > 0 && td->field_types == NULL) ||
            td->nfields > 16u || td->base >= mod->ntypes) {
            return false;
        }
        if (td->base != (TypeId)TID_VOID &&
            !is_ffi_safe_id_depth(mod, td->base, visiting)) {
            return false;
        }
        for (j = 0; j < td->nfields; j++) {
            if (td->field_types[j] == (TypeId)TID_VOID ||
                !is_ffi_safe_id_depth(mod, td->field_types[j], visiting)) {
                return false;
            }
        }
        return true;
    }
    if (k == TY_STRUCT) {
        if ((td->nfields > 0 && td->field_types == NULL) ||
            visiting[id] != 0u) {
            return false;
        }
        visiting[id] = 1u;
        for (j = 0; j < td->nfields; j++) {
            if (!is_ffi_safe_id_depth(mod, td->field_types[j], visiting)) {
                visiting[id] = 0u;
                return false;
            }
        }
        visiting[id] = 0u;
        return true;
    }
    return false;
}

static bool is_ffi_safe_id(const BcModule *mod, TypeId id) {
    uint8_t *visiting;
    bool ok;
    if (mod == NULL || mod->ntypes == 0 || id == TID_INVALID ||
        (size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    visiting = (uint8_t *)calloc(mod->ntypes, sizeof(uint8_t));
    if (visiting == NULL) {
        return false;
    }
    ok = is_ffi_safe_id_depth(mod, id, visiting);
    free(visiting);
    return ok;
}

static bool validate_function_shape(const BcModule *mod, uint32_t fi,
                                    const char **err) {
    const BcFunction *fn = &mod->funcs[fi];
    uint32_t j;
    bool is_extern;
    if (fn->name_len == 0 || fn->name_len > 255u || fn->name == NULL) {
        return vfail(err, "invalid function name");
    }
    if ((fn->flags & ~(BC_FUNC_EXTERN | BC_FUNC_EXPORT)) != 0) {
        return vfail(err, "invalid function flags");
    }
    is_extern = (fn->flags & BC_FUNC_EXTERN) != 0;
    if (is_extern && (fn->flags & BC_FUNC_EXPORT) != 0) {
        return vfail(err, "function cannot be both extern and exported");
    }
    if (!type_id_valid(mod, fn->ret_type)) {
        return vfail(err, "return type out of range");
    }
    if (type_kind_of(mod, fn->ret_type) != TY_VOID &&
        !type_valid_value(mod, fn->ret_type, true)) {
        return vfail(err, "invalid function return type");
    }
    if (fn->nparams > 255u) {
        return vfail(err, "too many parameters in function");
    }
    if (fn->nparams > fn->local_count) {
        return vfail(err, "parameter count exceeds local count");
    }
    if (fn->local_count > 0 && fn->local_types == NULL) {
        return vfail(err, "missing local type table");
    }
    for (j = 0; j < fn->local_count; j++) {
        /* Reference-typed locals are valid for source-declared reference
         * bindings and for the optimizer's inliner temporaries. */
        bool allow_ref = true;
        if (!type_valid_value(mod, fn->local_types[j], allow_ref)) {
            return vfail(err, "invalid local type");
        }
    }
    if (is_extern || (fn->flags & BC_FUNC_EXPORT) != 0) {
        if (is_extern) {
            if (fn->code_len != 0 || fn->code != NULL ||
                fn->local_count != fn->nparams) {
                return vfail(err, "invalid extern function shape");
            }
        }
        if (type_kind_of(mod, fn->ret_type) != TY_VOID &&
            !is_ffi_safe_id(mod, fn->ret_type)) {
            return vfail(err, is_extern ? "invalid extern return type"
                                        : "invalid export return type");
        }
        for (j = 0; j < fn->nparams; j++) {
            TypeKind pk = type_kind_of(mod, fn->local_types[j]);
            if (pk == TY_VOID || !is_ffi_safe_id(mod, fn->local_types[j])) {
                return vfail(err, is_extern ? "invalid extern parameter type"
                                            : "invalid export parameter type");
            }
        }
        if (is_extern) {
            return true;
        }
    }
    if (fn->code_len == 0 || fn->code == NULL) {
        return vfail(err, "missing function code");
    }
    if (fn->code_len > (uint32_t)INT32_MAX) {
        return vfail(err, "function code too large");
    }
    for (j = 0; j < fn->code_len; j++) {
        const BcInstr *ins = &fn->code[j];
        BcOp op = (BcOp)ins->op;
        if ((unsigned)op >= (unsigned)BC_OP_COUNT) {
            return vfail(err, "unknown opcode");
        }
        switch (op) {
        case BC_PUSH_I32: {
            int64_t val;
            if (ins->operand != 0) {
                return vfail(err, "invalid push operand");
            }
            val = bits_to_i64(ins->imm);
            if (val < INT32_MIN || val > INT32_MAX) {
                return vfail(err, "i32 constant out of range");
            }
            break;
        }
        case BC_PUSH_I64:
        case BC_PUSH_U64:
            if (ins->operand != 0) {
                return vfail(err, "invalid push operand");
            }
            break;
        case BC_PUSH_U32:
            if (ins->operand != 0 || ins->imm > UINT32_MAX) {
                return vfail(err, "u32 constant out of range");
            }
            break;
        case BC_PUSH_F32:
            if (ins->operand != 0 || ins->imm > UINT32_MAX) {
                return vfail(err, "f32 constant out of range");
            }
            break;
        case BC_PUSH_F64:
            if (ins->operand != 0) {
                return vfail(err, "invalid push operand");
            }
            break;
        case BC_PUSH_BOOL:
            if (ins->operand != 0 || ins->imm > 1u) {
                return vfail(err, "invalid bool constant");
            }
            break;
        case BC_PUSH_STR:
            if (ins->imm != 0 || ins->operand >= mod->nstrings) {
                return vfail(err, "invalid string constant reference");
            }
            break;
        case BC_LOAD:
        case BC_STORE:
            if (ins->imm != 0 || ins->operand >= fn->local_count) {
                return vfail(err, "local slot out of range");
            }
            break;
        case BC_GLOBAL_LOAD:
        case BC_GLOBAL_STORE:
            if (ins->imm != 0 || ins->operand >= mod->nglobals) {
                return vfail(err, "global slot out of range");
            }
            break;
        case BC_MAKE_GLOBAL_REF: {
            TypeId found;
            if (ins->imm > 1u || ins->operand >= mod->nglobals) {
                return vfail(err, "invalid global reference creation");
            }
            {
                TypeKind gk = type_kind_of(mod, mod->globals[ins->operand].type);
                if (gk == TY_REF_SHARED || gk == TY_REF_MUT ||
                    gk == TY_VOID) {
                    return vfail(err, "invalid global reference target");
                }
            }
            found = bc_ref_type(mod, mod->globals[ins->operand].type,
                                  ins->imm != 0);
            if (found == TID_INVALID) {
                return vfail(err, "missing reference type definition");
            }
            break;
        }
        case BC_JMP:
        case BC_JMP_IF_FALSE:
        case BC_JMP_IF_TRUE:
            if (ins->imm != 0 || ins->operand >= fn->code_len) {
                return vfail(err, "jump target out of range");
            }
            break;
        case BC_CALL:
            if (ins->imm != 0 || ins->operand >= mod->nfuncs) {
                return vfail(err, "call target out of range");
            }
            break;
        case BC_CALL_BUILTIN:
            if (ins->operand >= (uint32_t)BI_COUNT ||
                !bc_builtin_imm_valid(mod, ins->operand, ins->imm)) {
                return vfail(err, "invalid builtin call");
            }
            break;
        case BC_PUSH_FN: {
            const BcTypeDef *ftd;
            const BcFunction *target;
            uint32_t k;
            if (ins->operand >= mod->nfuncs || ins->imm >= mod->ntypes) {
                return vfail(err, "invalid function reference");
            }
            ftd = &mod->types[ins->imm];
            if (ftd->kind != (uint32_t)TY_FN_PTR ||
                (ftd->nfields > 0 && ftd->field_types == NULL)) {
                return vfail(err, "invalid function pointer type");
            }
            target = &mod->funcs[ins->operand];
            if (target->nparams != ftd->nfields ||
                target->ret_type != ftd->base) {
                return vfail(err, "function reference signature mismatch");
            }
            for (k = 0; k < ftd->nfields; k++) {
                if (target->local_types[k] != ftd->field_types[k]) {
                    return vfail(err, "function reference parameter mismatch");
                }
            }
            break;
        }
        case BC_CALL_INDIRECT: {
            const BcTypeDef *ftd;
            if (ins->operand >= mod->ntypes) {
                return vfail(err, "invalid indirect call type");
            }
            ftd = &mod->types[ins->operand];
            if (ftd->kind != (uint32_t)TY_FN_PTR ||
                ins->imm != (uint64_t)ftd->nfields ||
                (ftd->nfields > 0 && ftd->field_types == NULL)) {
                return vfail(err, "invalid indirect call");
            }
            break;
        }
        case BC_STRUCT_NEW:
            if (ins->imm != 0 || ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_STRUCT) {
                return vfail(err, "invalid struct construction");
            }
            break;
        case BC_ENUM_NEW: {
            uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
            uint32_t nargs = (uint32_t)(ins->imm >> 32);
            const BcTypeDef *td;
            if (ins->operand >= mod->ntypes) {
                return vfail(err, "invalid enum construction");
            }
            td = &mod->types[ins->operand];
            if (td->kind != (uint32_t)TY_ENUM ||
                variant >= td->nvariants ||
                nargs != td->variants[variant].nfields) {
                return vfail(err, "invalid enum construction");
            }
            break;
        }
        case BC_FIELD_GET:
        case BC_FIELD_SET:
            if (ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_STRUCT ||
                ins->imm >= mod->types[ins->operand].nfields) {
                return vfail(err, "invalid field access");
            }
            break;
        case BC_ENUM_TAG:
            if (ins->imm != 0 || ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_ENUM) {
                return vfail(err, "invalid enum tag access");
            }
            break;
        case BC_ENUM_PAYLOAD: {
            uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
            uint32_t field = (uint32_t)(ins->imm >> 32);
            const BcTypeDef *td;
            if (ins->operand >= mod->ntypes) {
                return vfail(err, "invalid enum payload access");
            }
            td = &mod->types[ins->operand];
            if (td->kind != (uint32_t)TY_ENUM ||
                variant >= td->nvariants ||
                field >= td->variants[variant].nfields) {
                return vfail(err, "invalid enum payload access");
            }
            break;
        }
        case BC_MAKE_REF: {
            TypeId found;
            if (ins->operand >= fn->local_count || ins->imm > 1u) {
                return vfail(err, "invalid reference creation");
            }
            if (!type_valid_value(mod, fn->local_types[ins->operand], false)) {
                return vfail(err, "invalid reference target type");
            }
            found = bc_ref_type(mod, fn->local_types[ins->operand],
                                  ins->imm != 0);
            if (found == TID_INVALID) {
                return vfail(err, "missing reference type definition");
            }
            break;
        }
        case BC_FIELD_REF: {
            const BcTypeDef *td;
            uint32_t field = (uint32_t)(ins->imm >> 32);
            if (ins->operand >= mod->ntypes ||
                (uint32_t)(ins->imm & UINT32_MAX) > 1u) {
                return vfail(err, "invalid field reference");
            }
            td = &mod->types[ins->operand];
            if (td->kind != (uint32_t)TY_STRUCT || field >= td->nfields ||
                !type_valid_value(mod, td->field_types[field], false)) {
                return vfail(err, "invalid field reference");
            }
            if (bc_ref_type(mod, td->field_types[field],
                              (ins->imm & 1u) != 0) == TID_INVALID) {
                return vfail(err, "missing reference type definition");
            }
            break;
        }
        case BC_DEREF_LOAD:
        case BC_DEREF_STORE:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_CAST: {
            TypeKind dk;
            if (ins->imm != 0 || ins->operand >= mod->ntypes) {
                return vfail(err, "invalid cast target");
            }
            dk = (TypeKind)mod->types[ins->operand].kind;
            if (!typekind_is_integer(dk) && !typekind_is_float(dk) &&
                dk != TY_PTR && dk != TY_PTR_MUT && dk != TY_REF_SHARED &&
                dk != TY_SLICE_SHARED) {
                return vfail(err, "invalid cast target");
            }
            break;
        }
        case BC_MAKE_SLICE: {
            TypeId st = (TypeId)ins->operand;
            TypeId at;
            if (st >= mod->ntypes ||
                (mod->types[st].kind != (uint32_t)TY_SLICE_SHARED &&
                 mod->types[st].kind != (uint32_t)TY_SLICE_MUT) ||
                ins->imm >= fn->local_count) {
                return vfail(err, "invalid slice creation");
            }
            at = fn->local_types[ins->imm];
            if (at >= mod->ntypes ||
                mod->types[at].kind != (uint32_t)TY_ARRAY ||
                mod->types[at].base != mod->types[st].base) {
                return vfail(err, "invalid slice source array");
            }
            break;
        }
        case BC_SLICE_NEW:
            if (ins->operand >= mod->ntypes ||
                (mod->types[ins->operand].kind !=
                     (uint32_t)TY_SLICE_SHARED &&
                 mod->types[ins->operand].kind !=
                     (uint32_t)TY_SLICE_MUT) ||
                ins->imm > AEGIR_MAX_ARRAY_LEN) {
                return vfail(err, "invalid slice literal");
            }
            break;
        case BC_SLICE_GET:
        case BC_SLICE_SET:
        case BC_SLICE_RANGE:
        case BC_SLICE_LEN:
        case BC_PTR_ADD:
        case BC_PTR_SUB:
            if (ins->imm != 0) {
                return vfail(err, "unexpected instruction immediate");
            }
            if (op == BC_PTR_ADD || op == BC_PTR_SUB) {
                if (ins->operand >= mod->ntypes ||
                    (mod->types[ins->operand].kind !=
                         (uint32_t)TY_PTR &&
                     mod->types[ins->operand].kind !=
                         (uint32_t)TY_PTR_MUT)) {
                    return vfail(err, "invalid pointer arithmetic type");
                }
            } else if (ins->operand != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_PTR_NULL:
            if (ins->imm != 0 || ins->operand >= mod->ntypes ||
                (mod->types[ins->operand].kind != (uint32_t)TY_PTR &&
                 mod->types[ins->operand].kind != (uint32_t)TY_PTR_MUT)) {
                return vfail(err, "invalid null pointer type");
            }
            break;
        case BC_FIELD_SET_LOCAL:
            if (ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_STRUCT ||
                (uint32_t)(ins->imm >> 32) >=
                    mod->types[ins->operand].nfields ||
                (ins->imm & UINT32_MAX) >= fn->local_count) {
                return vfail(err, "invalid local field assignment");
            }
            if ((uint32_t)(ins->imm >> 32) >= 16u) {
                return vfail(err, "invalid local field index");
            }
            break;
        case BC_FIELD_SET_REF:
            if (ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_STRUCT ||
                ins->imm >= mod->types[ins->operand].nfields) {
                return vfail(err, "invalid reference field assignment");
            }
            break;
        case BC_SPAWN:
            if (ins->operand >= mod->nfuncs ||
                (ins->imm & ~(BC_SPAWN_ASYNC_FLAG | BC_SPAWN_NARGS_MASK)) != 0) {
                return vfail(err, "invalid spawn target");
            }
            break;
        case BC_SCOPE_ENTER:
        case BC_SCOPE_EXIT:
        case BC_SCOPE_TRACK:
        case BC_SELECT_BEGIN:
        case BC_SELECT_RUN:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_SELECT_ARM:
            if (ins->operand > 3u || ins->imm != 0) {
                return vfail(err, "invalid select arm");
            }
            break;
        case BC_MAKE_CLOSURE: {
            TypeId ft = BC_CLOSURE_IMM_TYPE(ins->imm);
            uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
            const BcTypeDef *ftd;
            const BcFunction *callee;
            uint32_t cj;
            if (ins->operand >= mod->nfuncs || ft >= mod->ntypes) {
                return vfail(err, "invalid closure creation");
            }
            ftd = &mod->types[ft];
            callee = &mod->funcs[ins->operand];
            if (ftd->kind != (uint32_t)TY_FN ||
                (callee->flags & BC_FUNC_EXTERN) != 0 ||
                ncap > AEGIR_MAX_PARAMS ||
                ftd->nfields > AEGIR_MAX_PARAMS - ncap ||
                callee->nparams != ftd->nfields + ncap ||
                callee->ret_type != ftd->base ||
                (callee->nparams > 0 && callee->local_types == NULL)) {
                return vfail(err, "invalid closure creation");
            }
            for (cj = 0; cj < ftd->nfields; cj++) {
                if (callee->local_types[cj] != ftd->field_types[cj]) {
                    return vfail(err, "invalid closure target signature");
                }
            }
            for (cj = 0; cj < ncap; cj++) {
                TypeKind ck = type_kind_of(
                    mod, callee->local_types[ftd->nfields + cj]);
                if (ck == TY_VOID || ck == TY_REF_SHARED ||
                    ck == TY_REF_MUT || ck == TY_SLICE_SHARED ||
                    ck == TY_SLICE_MUT || ck == TY_PTR ||
                    ck == TY_PTR_MUT || ck == TY_THREAD) {
                    return vfail(err, "invalid closure capture type");
                }
            }
            break;
        }
        case BC_CALL_FN:
            if (ins->imm != 0 || ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_FN) {
                return vfail(err, "invalid indirect call type");
            }
            break;
        case BC_CONTRACT_CHECK:
            if ((unsigned)ins->operand > (unsigned)CONTRACT_DECREASES ||
                ins->imm != 0) {
                return vfail(err, "invalid contract check");
            }
            break;
        case BC_THROW:
            if (ins->imm != 0 ||
                !is_error_enum_type(mod, (TypeId)ins->operand)) {
                return vfail(err, "invalid throw operand");
            }
            break;
        case BC_EXC_CHECK:
            if (ins->imm != 0 || ins->operand >= fn->code_len) {
                return vfail(err, "invalid exception check target");
            }
            break;
        case BC_EXC_TAKE:
            if (ins->operand >= fn->local_count || ins->imm >= mod->ntypes ||
                fn->local_types[ins->operand] != (TypeId)ins->imm ||
                !is_error_enum_type(mod, (TypeId)ins->imm)) {
                return vfail(err, "invalid exception binding");
            }
            break;
        case BC_ZERO:
            if (ins->imm != 0 || ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind == (uint32_t)TY_VOID) {
                return vfail(err, "invalid zero value type");
            }
            break;
        case BC_EQ_STR:
        case BC_NE_STR:
        case BC_LT_STR:
        case BC_LE_STR:
        case BC_GT_STR:
        case BC_GE_STR:
        case BC_STR_GET:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_STR_FROM: {
            FmtValueKind kind;
            FormatSpec spec;
            if (!(ins->operand == (uint32_t)TID_STR ||
                  ins->operand == (uint32_t)TID_BOOL ||
                  ins->operand == (uint32_t)TID_I32 ||
                  ins->operand == (uint32_t)TID_I64 ||
                  ins->operand == (uint32_t)TID_U32 ||
                  ins->operand == (uint32_t)TID_U64 ||
                  ins->operand == (uint32_t)TID_F32 ||
                  ins->operand == (uint32_t)TID_F64)) {
                return vfail(err, "invalid string conversion source type");
            }
            if (!fmt_spec_valid_bits(ins->imm)) {
                return vfail(err, "invalid format specifier encoding");
            }
            switch ((TypeId)ins->operand) {
            case TID_STR: kind = FMT_VAL_STR; break;
            case TID_BOOL: kind = FMT_VAL_BOOL; break;
            case TID_I32: case TID_I64: kind = FMT_VAL_SIGNED; break;
            case TID_U32: case TID_U64: kind = FMT_VAL_UNSIGNED; break;
            case TID_F32: case TID_F64: kind = FMT_VAL_FLOAT; break;
            default:
                return vfail(err, "invalid string conversion source type");
            }
            spec = fmt_spec_unpack(ins->imm);
            if (!fmt_spec_validate_kind(&spec, kind, NULL, NULL)) {
                return vfail(err, "format specifier incompatible with source type");
            }
            break;
        }
        case BC_ARRAY_NEW:
            if (ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_ARRAY ||
                ins->imm != mod->types[ins->operand].array_len) {
                return vfail(err, "invalid array construction");
            }
            break;
        case BC_ARRAY_GET:
        case BC_ARRAY_GET_NC:
            if (ins->imm != 0 || ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_ARRAY) {
                return vfail(err, "invalid array indexing");
            }
            break;
        case BC_ARRAY_SET_LOCAL:
        case BC_ARRAY_SET_LOCAL_NC:
            if (ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_ARRAY ||
                ins->imm >= fn->local_count ||
                fn->local_types[ins->imm] != (TypeId)ins->operand) {
                return vfail(err, "invalid array index assignment");
            }
            break;
        case BC_SLOT_LOAD:
        case BC_SLOT_STORE:
        case BC_SLOT_RESERVE:
            if (ins->imm != 0 ||
                !type_valid_value(mod, (TypeId)ins->operand, false)) {
                return vfail(err, "invalid slot access");
            }
            break;
        case BC_BOX_FREE:
        case BC_BOX_NONNULL:
            if (ins->imm != 0 ||
                !layout_type_is_recursive(mod, (TypeId)ins->operand)) {
                return vfail(err, "invalid box operation");
            }
            break;
        case BC_STR_RETAIN:
        case BC_STR_RELEASE:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "invalid string rc operation");
            }
            break;
        case BC_SLOT_REF:
            if (ins->imm > 1u ||
                !type_valid_value(mod, (TypeId)ins->operand, false) ||
                bc_ref_type(mod, (TypeId)ins->operand, ins->imm != 0) ==
                    TID_INVALID) {
                return vfail(err, "invalid slot reference");
            }
            break;
        case BC_SLOT_GET_OPT: {
            TypeId opt;
            const BcTypeDef *otd;
            if (!type_valid_value(mod, (TypeId)ins->operand, false) ||
                ins->imm > UINT32_MAX) {
                return vfail(err, "invalid slot_get_opt access");
            }
            opt = (TypeId)ins->imm;
            if (opt >= mod->ntypes) {
                return vfail(err, "invalid slot_get_opt option type");
            }
            otd = &mod->types[opt];
            if (otd->kind != (uint32_t)TY_ENUM || otd->nvariants != 2u ||
                otd->variants[0].nfields != 0u ||
                otd->variants[1].nfields != 1u ||
                otd->variants[1].field_types[0] !=
                    (TypeId)ins->operand) {
                return vfail(err, "invalid slot_get_opt option type");
            }
            break;
        }
        case BC_SLOT_TRY_PUSH:
            if (ins->imm != 0 ||
                !type_valid_value(mod, (TypeId)ins->operand, false)) {
                return vfail(err, "invalid slot_try_push access");
            }
            break;
        case BC_NOP:
        case BC_POP:
        case BC_NOT_BOOL:
        case BC_EQ_BOOL:
        case BC_NE_BOOL:
        case BC_RETURN_VALUE:
        case BC_RETURN_VOID:
        case BC_TRAP_INTERNAL:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_NEG_I32:
        case BC_NEG_I64:
        case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
        case BC_DIV_I32: case BC_MOD_I32:
        case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
        case BC_DIV_I64: case BC_MOD_I64:
        case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
        case BC_DIV_U32: case BC_MOD_U32:
        case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
        case BC_DIV_U64: case BC_MOD_U64:
            if (ins->imm != 0 ||
                (ins->operand != 0 && ins->operand != BC_OPF_NOCHECK)) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_NEG_F32: case BC_NEG_F64:
        case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
        case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
        case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
        case BC_GT_F32: case BC_GE_F32:
        case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
        case BC_GT_F64: case BC_GE_F64:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        case BC_AND_I32: case BC_AND_I64:
        case BC_AND_U32: case BC_AND_U64:
        case BC_OR_I32: case BC_OR_I64:
        case BC_OR_U32: case BC_OR_U64:
        case BC_XOR_I32: case BC_XOR_I64:
        case BC_XOR_U32: case BC_XOR_U64:
        case BC_SHL_I32: case BC_SHL_I64:
        case BC_SHL_U32: case BC_SHL_U64:
        case BC_SHR_I32: case BC_SHR_I64:
        case BC_SHR_U32: case BC_SHR_U64:
        case BC_BITNOT_I32: case BC_BITNOT_I64:
        case BC_BITNOT_U32: case BC_BITNOT_U64:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        default:
            if (ins->operand != 0 || ins->imm != 0) {
                return vfail(err, "unexpected instruction operand");
            }
            break;
        }
    }
    {
        BcOp last = (BcOp)fn->code[fn->code_len - 1u].op;
        if (last != BC_RETURN_VALUE && last != BC_RETURN_VOID &&
            last != BC_TRAP_INTERNAL) {
            return vfail(err, "function does not end with a terminator");
        }
    }
    return true;
}

typedef struct StackSet {
    int32_t *heads;
    uint8_t *visited;
    uint32_t *work;
    uint32_t work_head;
    uint32_t work_tail;
} StackSet;

static bool v_stack_equal(const Verifier *v, int32_t a, int32_t b) {
    if (a == b) {
        return true;
    }
    if (a < 0 || b < 0) {
        return false;
    }
    if (v->nodes[a].depth != v->nodes[b].depth) {
        return false;
    }
    while (a != b && a >= 0 && b >= 0) {
        if (v->nodes[a].type != v->nodes[b].type) {
            return false;
        }
        a = v->nodes[a].next;
        b = v->nodes[b].next;
    }
    return a == b;
}

static bool ss_seed(const Verifier *v, StackSet *ss, uint32_t pc,
                    int32_t head, const char **err) {
    if (ss->visited[pc]) {
        if (!v_stack_equal(v, ss->heads[pc], head)) {
            return vfail(err, "inconsistent stack at control-flow join");
        }
        return true;
    }
    ss->visited[pc] = 1;
    ss->heads[pc] = head;
    ss->work[ss->work_tail++] = pc;
    return true;
}

static bool verify_cfg(const BcModule *mod, const BcFunction *fn,
                       const char **err) {
    Verifier v;
    StackSet ss;
    size_t node_bytes = 0;
    size_t head_bytes = 0;
    size_t work_bytes = 0;
    uint32_t pc;
    uint32_t unseen = 0; /* everything before it has been visited */
    bool ok = false;

    memset(&v, 0, sizeof(v));
    memset(&ss, 0, sizeof(ss));
    if (fn->code_len == 0) {
        return vfail(err, "empty function");
    }
    v.mod = mod;
    v.fn = fn;
    v.node_cap = fn->code_len + 1u;
    if (util_mul_overflow((size_t)v.node_cap, sizeof(VNode), &node_bytes) ||
        util_mul_overflow((size_t)fn->code_len, sizeof(int32_t),
                          &head_bytes) ||
        util_mul_overflow((size_t)fn->code_len, sizeof(uint32_t),
                          &work_bytes)) {
        return vfail(err, "verifier allocation size overflow");
    }
    v.nodes = (VNode *)calloc(1, node_bytes);
    ss.heads = (int32_t *)malloc(head_bytes);
    ss.visited = (uint8_t *)calloc((size_t)fn->code_len, sizeof(uint8_t));
    ss.work = (uint32_t *)malloc(work_bytes);
    if (v.nodes == NULL || ss.heads == NULL || ss.visited == NULL ||
        ss.work == NULL) {
        (void)vfail(err, "out of memory during verification");
        goto cleanup;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        ss.heads[pc] = -1;
    }
    ss.work_head = 0;
    ss.work_tail = 0;
    if (!ss_seed(&v, &ss, 0, -1, err)) {
        goto cleanup;
    }

    for (;;) {
        while (ss.work_head < ss.work_tail) {
            uint32_t cur = ss.work[ss.work_head++];
            const BcInstr *ins = &fn->code[cur];
            BcOp op = (BcOp)ins->op;
            int32_t head = ss.heads[cur];
            int32_t out_head = head;
            TypeId int_ty = TID_I32;
            bool fallthrough = true;
            uint32_t target = UINT32_MAX;
            bool has_target = false;
            bool reset_target = false;

            if (op == BC_NOP) {
                /* no stack effect */
            } else if (op == BC_PUSH_I32) {
                if (!v_push(&v, &out_head, TID_I32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_I64) {
                if (!v_push(&v, &out_head, TID_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_U32) {
                if (!v_push(&v, &out_head, TID_U32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_U64) {
                if (!v_push(&v, &out_head, TID_U64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_F32) {
                if (ins->imm > UINT64_C(0xFFFFFFFF)) {
                    (void)vfail(err, "invalid f32 literal bits");
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_F32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_F64) {
                if (!v_push(&v, &out_head, TID_F64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_BOOL) {
                if (!v_push(&v, &out_head, TID_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_STR) {
                if (!v_push(&v, &out_head, TID_STR)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_LOAD) {
                if (!v_push(&v, &out_head, fn->local_types[ins->operand])) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_STORE) {
                if (!v_pop_expect(&v, &out_head,
                                  fn->local_types[ins->operand], err)) {
                    goto cleanup;
                }
            } else if (op == BC_GLOBAL_LOAD) {
                if (ins->operand >= mod->nglobals ||
                    !v_push(&v, &out_head,
                            mod->globals[ins->operand].type)) {
                    (void)vfail(err, "invalid global load");
                    goto cleanup;
                }
            } else if (op == BC_GLOBAL_STORE) {
                if (ins->operand >= mod->nglobals ||
                    !v_pop_expect(&v, &out_head,
                                  mod->globals[ins->operand].type, err)) {
                    goto cleanup;
                }
            } else if (op == BC_POP) {
                if (!v_pop_any(&v, &out_head, err)) {
                    goto cleanup;
                }
            } else if (op == BC_NEG_I32) {
                if (!v_pop_expect(&v, &out_head, TID_I32, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_I32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_NEG_I64) {
                if (!v_pop_expect(&v, &out_head, TID_I64, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_NEG_F32) {
                if (!v_pop_expect(&v, &out_head, TID_F32, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_F32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_NEG_F64) {
                if (!v_pop_expect(&v, &out_head, TID_F64, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_F64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op >= BC_ADD_F32 && op <= BC_GE_F64) {
                TypeId fty;
                bool cmp;
                if (op == BC_ADD_F32 || op == BC_SUB_F32 ||
                    op == BC_MUL_F32 || op == BC_DIV_F32 ||
                    op == BC_EQ_F32 || op == BC_NE_F32 ||
                    op == BC_LT_F32 || op == BC_LE_F32 ||
                    op == BC_GT_F32 || op == BC_GE_F32) {
                    fty = TID_F32;
                    cmp = !(op >= BC_ADD_F32 && op <= BC_DIV_F32);
                } else if (op == BC_ADD_F64 || op == BC_SUB_F64 ||
                           op == BC_MUL_F64 || op == BC_DIV_F64 ||
                           op == BC_EQ_F64 || op == BC_NE_F64 ||
                           op == BC_LT_F64 || op == BC_LE_F64 ||
                           op == BC_GT_F64 || op == BC_GE_F64) {
                    fty = TID_F64;
                    cmp = !(op >= BC_ADD_F64 && op <= BC_DIV_F64);
                } else {
                    (void)vfail(err, "invalid float opcode");
                    goto cleanup;
                }
                if (!v_pop_expect(&v, &out_head, fty, err) ||
                    !v_pop_expect(&v, &out_head, fty, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, cmp ? (TypeId)TID_BOOL : fty)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_NOT_BOOL) {
                if (!v_pop_expect(&v, &out_head, TID_BOOL, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_EQ_BOOL || op == BC_NE_BOOL) {
                if (!v_pop_expect(&v, &out_head, TID_BOOL, err) ||
                    !v_pop_expect(&v, &out_head, TID_BOOL, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_AND_I32 || op == BC_AND_I64 ||
                       op == BC_AND_U32 || op == BC_AND_U64 ||
                       op == BC_OR_I32 || op == BC_OR_I64 ||
                       op == BC_OR_U32 || op == BC_OR_U64 ||
                       op == BC_XOR_I32 || op == BC_XOR_I64 ||
                       op == BC_XOR_U32 || op == BC_XOR_U64 ||
                       op == BC_SHL_I32 || op == BC_SHL_I64 ||
                       op == BC_SHL_U32 || op == BC_SHL_U64 ||
                       op == BC_SHR_I32 || op == BC_SHR_I64 ||
                       op == BC_SHR_U32 || op == BC_SHR_U64 ||
                       op == BC_BITNOT_I32 || op == BC_BITNOT_I64 ||
                       op == BC_BITNOT_U32 || op == BC_BITNOT_U64) {
                bool is_unary = false;
                TypeId bt = bitwise_op_type(op, &is_unary);
                if (!v_pop_expect(&v, &out_head, bt, err)) {
                    goto cleanup;
                }
                if (!is_unary &&
                    !v_pop_expect(&v, &out_head, bt, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, bt)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op >= BC_ADD_I32 && op <= BC_GE_U64) {
                int int_ty_ok = 0;
                switch (op) {
                case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
                case BC_DIV_I32: case BC_MOD_I32: case BC_EQ_I32:
                case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
                case BC_GT_I32: case BC_GE_I32:
                    int_ty = TID_I32; int_ty_ok = 1; break;
                case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
                case BC_DIV_I64: case BC_MOD_I64: case BC_EQ_I64:
                case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
                case BC_GT_I64: case BC_GE_I64:
                    int_ty = TID_I64; int_ty_ok = 1; break;
                case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
                case BC_DIV_U32: case BC_MOD_U32: case BC_EQ_U32:
                case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
                case BC_GT_U32: case BC_GE_U32:
                    int_ty = TID_U32; int_ty_ok = 1; break;
                case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
                case BC_DIV_U64: case BC_MOD_U64: case BC_EQ_U64:
                case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
                case BC_GT_U64: case BC_GE_U64:
                    int_ty = TID_U64; int_ty_ok = 1; break;
                default:
                    break;
                }
                if (int_ty_ok == 0) {
                    (void)vfail(err, "invalid typed binary opcode");
                    goto cleanup;
                }
                if (!v_pop_expect(&v, &out_head, int_ty, err) ||
                    !v_pop_expect(&v, &out_head, int_ty, err)) {
                    goto cleanup;
                }
                {
                    bool is_cmp = (op >= BC_EQ_I32 && op <= BC_GE_U64);
                    if (!v_push(&v, &out_head,
                                is_cmp ? (TypeId)TID_BOOL : int_ty)) {
                        (void)vfail(err, "verifier node overflow");
                        goto cleanup;
                    }
                }
            } else if (op == BC_EQ_STR || op == BC_NE_STR ||
                       op == BC_LT_STR || op == BC_LE_STR ||
                       op == BC_GT_STR || op == BC_GE_STR) {
                if (!v_pop_expect(&v, &out_head, TID_STR, err) ||
                    !v_pop_expect(&v, &out_head, TID_STR, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_STR_GET) {
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_STR, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_I32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_STR_FROM) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_STR)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_ARRAY_NEW) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t ai;
                for (ai = 0; ai < td->array_len; ai++) {
                    if (!v_pop_expect(&v, &out_head, td->base, err)) {
                        goto cleanup;
                    }
                }
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_ARRAY_GET || op == BC_ARRAY_GET_NC) {
                const BcTypeDef *td = &mod->types[ins->operand];
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, td->base)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_ARRAY_SET_LOCAL ||
                       op == BC_ARRAY_SET_LOCAL_NC) {
                const BcTypeDef *td = &mod->types[ins->operand];
                if (!v_pop_expect(&v, &out_head, td->base, err) ||
                    !v_pop_expect(&v, &out_head, TID_I64, err)) {
                    goto cleanup;
                }
            } else if (op == BC_SLOT_LOAD) {
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_BUF, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLOT_RESERVE) {
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_BUF, err)) {
                    goto cleanup;
                }
            } else if (op == BC_BOX_FREE) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand, err)) {
                    goto cleanup;
                }
            } else if (op == BC_BOX_NONNULL) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_STR_RETAIN) {
                if (!v_pop_expect(&v, &out_head, TID_STR, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_STR)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_STR_RELEASE) {
                if (!v_pop_expect(&v, &out_head, TID_STR, err)) {
                    goto cleanup;
                }
            } else if (op == BC_SLOT_REF) {
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_BUF, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head,
                            bc_ref_type(mod, (TypeId)ins->operand,
                                          ins->imm != 0))) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_FIELD_REF) {
                TypeId fty = mod->types[ins->operand]
                                 .field_types[(uint32_t)(ins->imm >> 32)];
                bool want_mut = (ins->imm & 1u) != 0;
                const BcTypeDef *rtd;
                if (out_head < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                rtd = bc_type(mod, v.nodes[out_head].type);
                if (rtd == NULL || rtd->base != (TypeId)ins->operand ||
                    (rtd->kind != (uint32_t)TY_REF_MUT &&
                     (want_mut || rtd->kind != (uint32_t)TY_REF_SHARED))) {
                    (void)vfail(err, "field borrow through a wrong reference");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head,
                            bc_ref_type(mod, fty, want_mut))) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLOT_STORE) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err) ||
                    !v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_BUF, err)) {
                    goto cleanup;
                }
            } else if (op == BC_SLOT_GET_OPT) {
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_BUF, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, (TypeId)ins->imm)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLOT_TRY_PUSH) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err) ||
                    !v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_BUF, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_CONTRACT_CHECK) {
                if ((unsigned)ins->operand > (unsigned)CONTRACT_DECREASES ||
                    ins->imm != 0) {
                    (void)vfail(err, "invalid contract check");
                    goto cleanup;
                }
                if (!v_pop_expect(&v, &out_head, TID_BOOL, err)) {
                    goto cleanup;
                }
            } else if (op == BC_JMP) {
                fallthrough = false;
                has_target = true;
                target = ins->operand;
            } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
                if (!v_pop_expect(&v, &out_head, TID_BOOL, err)) {
                    goto cleanup;
                }
                has_target = true;
                target = ins->operand;
            } else if (op == BC_CALL) {
                const BcFunction *callee = &mod->funcs[ins->operand];
                uint32_t ai;
                for (ai = callee->nparams; ai > 0; ai--) {
                    if (!v_pop_expect(&v, &out_head,
                                      callee->local_types[ai - 1u], err)) {
                        goto cleanup;
                    }
                }
                if (type_kind_of(mod, callee->ret_type) != TY_VOID) {
                    if (!v_push(&v, &out_head, callee->ret_type)) {
                        (void)vfail(err, "verifier node overflow");
                        goto cleanup;
                    }
                }
            } else if (op == BC_CALL_BUILTIN) {
                uint32_t np = 0;
                TypeId rty = TID_VOID;
                uint32_t bi;
                if (!bc_builtin_shape(mod, ins->operand, ins->imm, &np,
                                      &rty)) {
                    (void)vfail(err, "invalid builtin signature");
                    goto cleanup;
                }
                for (bi = np; bi > 0; bi--) {
                    BcBuiltinParam bp;
                    TypeId want;
                    if (!bc_builtin_param(mod, ins->operand, ins->imm,
                                          bi - 1u, &bp)) {
                        (void)vfail(err, "invalid builtin parameter");
                        goto cleanup;
                    }
                    want = bp.type;
                    if (bp.is_ref) {
                        want = bc_ref_type(mod, bp.type, bp.is_mut);
                        if (want == TID_INVALID) {
                            (void)vfail(err, "missing builtin reference type");
                            goto cleanup;
                        }
                    }
                    if (!v_pop_expect(&v, &out_head, want, err)) {
                        goto cleanup;
                    }
                }
                if (rty != TID_VOID) {
                    if (!v_push(&v, &out_head, rty)) {
                        (void)vfail(err, "verifier node overflow");
                        goto cleanup;
                    }
                }
            } else if (op == BC_PUSH_FN) {
                if (!v_push(&v, &out_head, (TypeId)ins->imm)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_CALL_INDIRECT) {
                const BcTypeDef *ftd = &mod->types[ins->operand];
                uint32_t ai;
                for (ai = ftd->nfields; ai > 0; ai--) {
                    if (!v_pop_expect(&v, &out_head, ftd->field_types[ai - 1u],
                                      err)) {
                        goto cleanup;
                    }
                }
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand, err)) {
                    goto cleanup;
                }
                if (ftd->base != (TypeId)TID_VOID) {
                    if (!v_push(&v, &out_head, ftd->base)) {
                        (void)vfail(err, "verifier node overflow");
                        goto cleanup;
                    }
                }
            } else if (op == BC_SPAWN) {
                uint32_t ai;
                uint32_t nargs;
                const BcFunction *callee;
                bool is_async = (ins->imm & BC_SPAWN_ASYNC_FLAG) != 0;
                if (ins->operand >= mod->nfuncs) {
                    (void)vfail(err, "spawn target out of range");
                    goto cleanup;
                }
                nargs = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
                callee = &mod->funcs[ins->operand];
                if ((callee->flags & BC_FUNC_EXTERN) != 0 ||
                    nargs != callee->nparams ||
                    callee->ret_type != TID_VOID) {
                    (void)vfail(err, "invalid spawn target");
                    goto cleanup;
                }
                for (ai = callee->nparams; ai > 0; ai--) {
                    TypeKind pk =
                        type_kind_of(mod, callee->local_types[ai - 1u]);
                    if ((is_async && (pk == TY_REF_SHARED || pk == TY_REF_MUT)) ||
                        pk == TY_THREAD || pk == TY_VOID) {
                        (void)vfail(err, "invalid spawn parameter type");
                        goto cleanup;
                    }
                    if (!v_pop_expect(&v, &out_head,
                                      callee->local_types[ai - 1u], err)) {
                        goto cleanup;
                    }
                }
                if (!v_push(&v, &out_head, TID_THREAD)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SCOPE_ENTER || op == BC_SCOPE_EXIT ||
                       op == BC_SELECT_BEGIN) {
                /* no stack effect */
            } else if (op == BC_SCOPE_TRACK) {
                TypeId top = TID_INVALID;
                if (!v_top_type(&v, out_head, &top) || top != TID_THREAD) {
                    (void)vfail(err, "scope track requires a Thread operand");
                    goto cleanup;
                }
            } else if (op == BC_SELECT_RUN) {
                if (!v_push(&v, &out_head, TID_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SELECT_ARM) {
                uint32_t kind = ins->operand;
                if (kind == 0u) {
                    TypeId ref_ty = TID_INVALID;
                    TypeId chan_ty = TID_INVALID;
                    TypeId payload = TID_INVALID;
                    if (!v_top_type(&v, out_head, &ref_ty) ||
                        (size_t)ref_ty >= (size_t)mod->ntypes ||
                        mod->types[ref_ty].kind != (uint32_t)TY_REF_MUT) {
                        (void)vfail(err, "select recv requires a mutable borrow");
                        goto cleanup;
                    }
                    if (!v_pop_any(&v, &out_head, err) ||
                        !v_top_type(&v, out_head, &chan_ty)) {
                        (void)vfail(err, "select recv requires a channel");
                        goto cleanup;
                    }
                    if (!verify_chan_payload(mod, chan_ty, &payload) ||
                        mod->types[ref_ty].base != payload) {
                        (void)vfail(err, "select recv type mismatch");
                        goto cleanup;
                    }
                    if (!v_pop_any(&v, &out_head, err)) {
                        goto cleanup;
                    }
                } else if (kind == 1u) {
                    TypeId val_ty = TID_INVALID;
                    TypeId chan_ty = TID_INVALID;
                    TypeId payload = TID_INVALID;
                    if (!v_top_type(&v, out_head, &val_ty) ||
                        !v_pop_any(&v, &out_head, err) ||
                        !v_top_type(&v, out_head, &chan_ty)) {
                        (void)vfail(err, "select send requires a channel and value");
                        goto cleanup;
                    }
                    if (!verify_chan_payload(mod, chan_ty, &payload) ||
                        payload != val_ty) {
                        (void)vfail(err, "select send type mismatch");
                        goto cleanup;
                    }
                    if (!v_pop_any(&v, &out_head, err)) {
                        goto cleanup;
                    }
                } else if (kind == 2u) {
                    TypeId chan_ty = TID_INVALID;
                    TypeId payload = TID_INVALID;
                    if (!v_top_type(&v, out_head, &chan_ty) ||
                        !verify_chan_payload(mod, chan_ty, &payload) ||
                        !v_pop_any(&v, &out_head, err)) {
                        (void)vfail(err, "select closed requires a channel");
                        goto cleanup;
                    }
                }
            } else if (op == BC_MAKE_CLOSURE) {
                TypeId ft = BC_CLOSURE_IMM_TYPE(ins->imm);
                uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
                const BcTypeDef *ftd = &mod->types[ft];
                const BcFunction *callee = &mod->funcs[ins->operand];
                uint32_t ai;
                for (ai = ncap; ai > 0; ai--) {
                    if (!v_pop_expect(
                            &v, &out_head,
                            callee->local_types[ftd->nfields + ai - 1u],
                            err)) {
                        goto cleanup;
                    }
                }
                if (!v_push(&v, &out_head, ft)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_CALL_FN) {
                const BcTypeDef *ftd = &mod->types[ins->operand];
                uint32_t np = ftd->nfields;
                uint32_t ai;
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err)) {
                    goto cleanup;
                }
                for (ai = np; ai > 0; ai--) {
                    if (!v_pop_expect(&v, &out_head,
                                      ftd->field_types[ai - 1u], err)) {
                        goto cleanup;
                    }
                }
                if (type_kind_of(mod, ftd->base) != TY_VOID) {
                    if (!v_push(&v, &out_head, ftd->base)) {
                        (void)vfail(err, "verifier node overflow");
                        goto cleanup;
                    }
                }
            } else if (op == BC_STRUCT_NEW) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t fi;
                for (fi = td->nfields; fi > 0; fi--) {
                    if (!v_pop_expect(&v, &out_head,
                                      td->field_types[fi - 1u], err)) {
                        goto cleanup;
                    }
                }
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_ENUM_NEW) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
                const BcVariantDef *vd = &td->variants[variant];
                uint32_t pi;
                for (pi = vd->nfields; pi > 0; pi--) {
                    if (!v_pop_expect(&v, &out_head,
                                      vd->field_types[pi - 1u], err)) {
                        goto cleanup;
                    }
                }
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_FIELD_GET) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t fi = (uint32_t)ins->imm;
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, td->field_types[fi])) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_FIELD_SET) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t fi = (uint32_t)ins->imm;
                if (!v_pop_expect(&v, &out_head, td->field_types[fi], err) ||
                    !v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err)) {
                    goto cleanup;
                }
            } else if (op == BC_FIELD_SET_LOCAL) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t field = (uint32_t)(ins->imm >> 32);
                uint32_t slot = (uint32_t)(ins->imm & UINT32_MAX);
                if (fn->local_types[slot] != (TypeId)ins->operand ||
                    !v_pop_expect(&v, &out_head, td->field_types[field],
                                  err)) {
                    goto cleanup;
                }
            } else if (op == BC_FIELD_SET_REF) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t field = (uint32_t)ins->imm;
                TypeId ref_ty;
                const BcTypeDef *rtd;
                if (!v_pop_expect(&v, &out_head, td->field_types[field],
                                  err)) {
                    goto cleanup;
                }
                if (out_head < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                ref_ty = v.nodes[out_head].type;
                rtd = bc_type(mod, ref_ty);
                if (rtd == NULL || rtd->kind != (uint32_t)TY_REF_MUT ||
                    rtd->base != (TypeId)ins->operand) {
                    (void)vfail(err,
                               "field write through non-mutable reference");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
            } else if (op == BC_ENUM_TAG) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TID_U32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_ENUM_PAYLOAD) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
                uint32_t field = (uint32_t)(ins->imm >> 32);
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand,
                                  err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head,
                            td->variants[variant].field_types[field])) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_MAKE_REF) {
                TypeId target_ty = fn->local_types[ins->operand];
                TypeId ref_ty = bc_ref_type(mod, target_ty,
                                              ins->imm != 0);
                if (ref_ty == TID_INVALID) {
                    (void)vfail(err, "missing reference type");
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, ref_ty)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_MAKE_GLOBAL_REF) {
                TypeId target_ty = mod->globals[ins->operand].type;
                TypeId ref_ty = bc_ref_type(mod, target_ty,
                                              ins->imm != 0);
                if (ref_ty == TID_INVALID) {
                    (void)vfail(err, "missing reference type");
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, ref_ty)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_DEREF_LOAD) {
                TypeId ref_ty;
                const BcTypeDef *td;
                if (out_head < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                ref_ty = v.nodes[out_head].type;
                td = bc_type(mod, ref_ty);
                if (td == NULL ||
                    (td->kind != (uint32_t)TY_REF_SHARED &&
                     td->kind != (uint32_t)TY_REF_MUT &&
                     td->kind != (uint32_t)TY_PTR &&
                     td->kind != (uint32_t)TY_PTR_MUT)) {
                    (void)vfail(err, "deref of non-reference or non-pointer");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head, td->base)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_DEREF_STORE) {
                TypeId val_ty;
                TypeId ref_ty;
                int32_t ref_head;
                const BcTypeDef *td;
                if (out_head < 0 || v.nodes[out_head].next < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                val_ty = v.nodes[out_head].type;
                ref_head = v.nodes[out_head].next;
                ref_ty = v.nodes[ref_head].type;
                td = bc_type(mod, ref_ty);
                if (td == NULL ||
                    (td->kind != (uint32_t)TY_REF_MUT &&
                     td->kind != (uint32_t)TY_PTR_MUT)) {
                    (void)vfail(err, "write through immutable reference or pointer");
                    goto cleanup;
                }
                if (val_ty != td->base) {
                    (void)vfail(err, "operand type mismatch");
                    goto cleanup;
                }
                out_head = v.nodes[ref_head].next;
            } else if (op == BC_CAST) {
                TypeId src_ty;
                TypeKind sk;
                TypeKind dk;
                if (out_head < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                dk = type_kind_of(mod, (TypeId)ins->operand);
                src_ty = v.nodes[out_head].type;
                sk = type_kind_of(mod, src_ty);
                if (dk == TY_PTR || dk == TY_PTR_MUT) {
                    const BcTypeDef *std;
                    const BcTypeDef *dtd = bc_type(mod, (TypeId)ins->operand);
                    bool src_mut;
                    if (sk != TY_REF_SHARED && sk != TY_REF_MUT &&
                        sk != TY_SLICE_SHARED && sk != TY_SLICE_MUT &&
                        sk != TY_PTR && sk != TY_PTR_MUT) {
                        (void)vfail(err, "invalid pointer cast operand");
                        goto cleanup;
                    }
                    std = bc_type(mod, src_ty);
                    if (std == NULL || dtd == NULL) {
                        (void)vfail(err, "invalid pointer cast operand");
                        goto cleanup;
                    }
                    if (sk != TY_PTR && sk != TY_PTR_MUT &&
                        std->base != dtd->base) {
                        (void)vfail(err, "pointer cast element mismatch");
                        goto cleanup;
                    }
                    src_mut = sk == TY_REF_MUT || sk == TY_SLICE_MUT ||
                              sk == TY_PTR_MUT;
                    if (dk == TY_PTR_MUT && !src_mut) {
                        (void)vfail(err, "mutable pointer from shared view");
                        goto cleanup;
                    }
                } else if (dk == TY_REF_SHARED || dk == TY_SLICE_SHARED) {
                    if (!typekind_is_shared_reborrow(sk, dk) ||
                        mod->types[src_ty].base !=
                            mod->types[ins->operand].base) {
                        (void)vfail(err, "invalid shared reborrow operand");
                        goto cleanup;
                    }
                } else if (!typekind_is_integer(dk) &&
                           !typekind_is_float(dk)) {
                    (void)vfail(err, "invalid cast target type");
                    goto cleanup;
                } else if (!typekind_is_integer(sk) && sk != TY_BOOL &&
                           !typekind_is_float(sk)) {
                    (void)vfail(err, "invalid cast operand type");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_MAKE_SLICE) {
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLICE_NEW) {
                const BcTypeDef *td = &mod->types[ins->operand];
                uint32_t ai;
                for (ai = 0; ai < (uint32_t)ins->imm; ai++) {
                    if (!v_pop_expect(&v, &out_head, td->base, err)) {
                        goto cleanup;
                    }
                }
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLICE_GET) {
                TypeId sl_ty;
                const BcTypeDef *td;
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    out_head < 0) {
                    if (out_head < 0) {
                        (void)vfail(err, "stack underflow");
                    }
                    goto cleanup;
                }
                sl_ty = v.nodes[out_head].type;
                td = bc_type(mod, sl_ty);
                if (td == NULL ||
                    (td->kind != (uint32_t)TY_SLICE_SHARED &&
                     td->kind != (uint32_t)TY_SLICE_MUT)) {
                    (void)vfail(err, "slice index of non-slice");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head, td->base)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLICE_SET) {
                TypeId val_ty;
                TypeId sl_ty;
                const BcTypeDef *td;
                int32_t idx_head;
                int32_t sl_head;
                if (out_head < 0 || v.nodes[out_head].next < 0 ||
                    v.nodes[v.nodes[out_head].next].next < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                val_ty = v.nodes[out_head].type;
                idx_head = v.nodes[out_head].next;
                if (v.nodes[idx_head].type != (TypeId)TID_I64) {
                    (void)vfail(err, "slice index type mismatch");
                    goto cleanup;
                }
                sl_head = v.nodes[idx_head].next;
                sl_ty = v.nodes[sl_head].type;
                td = bc_type(mod, sl_ty);
                if (td == NULL || td->kind != (uint32_t)TY_SLICE_MUT) {
                    (void)vfail(err, "slice write requires mutable slice");
                    goto cleanup;
                }
                if (val_ty != td->base) {
                    (void)vfail(err, "slice element type mismatch");
                    goto cleanup;
                }
                out_head = v.nodes[sl_head].next;
            } else if (op == BC_SLICE_RANGE) {
                TypeId sl_ty;
                const BcTypeDef *td;
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    !v_pop_expect(&v, &out_head, TID_I64, err) ||
                    out_head < 0) {
                    if (out_head < 0) {
                        (void)vfail(err, "stack underflow");
                    }
                    goto cleanup;
                }
                sl_ty = v.nodes[out_head].type;
                td = bc_type(mod, sl_ty);
                if (td == NULL ||
                    (td->kind != (uint32_t)TY_SLICE_SHARED &&
                     td->kind != (uint32_t)TY_SLICE_MUT)) {
                    (void)vfail(err, "range on non-slice");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head, sl_ty)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_SLICE_LEN) {
                TypeId sl_ty;
                const BcTypeDef *td;
                if (out_head < 0) {
                    (void)vfail(err, "stack underflow");
                    goto cleanup;
                }
                sl_ty = v.nodes[out_head].type;
                td = bc_type(mod, sl_ty);
                if (td == NULL ||
                    (td->kind != (uint32_t)TY_SLICE_SHARED &&
                     td->kind != (uint32_t)TY_SLICE_MUT)) {
                    (void)vfail(err, "slice_len on non-slice");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head, TID_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PTR_NULL) {
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PTR_ADD || op == BC_PTR_SUB) {
                TypeId pt;
                const BcTypeDef *td;
                if (!v_pop_expect(&v, &out_head, TID_I64, err) ||
                    out_head < 0) {
                    if (out_head < 0) {
                        (void)vfail(err, "stack underflow");
                    }
                    goto cleanup;
                }
                pt = v.nodes[out_head].type;
                td = bc_type(mod, pt);
                if (td == NULL ||
                    (td->kind != (uint32_t)TY_PTR &&
                     td->kind != (uint32_t)TY_PTR_MUT) ||
                    pt != (TypeId)ins->operand) {
                    (void)vfail(err, "pointer arithmetic type mismatch");
                    goto cleanup;
                }
                out_head = v.nodes[out_head].next;
                if (!v_push(&v, &out_head, pt)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_RETURN_VALUE) {
                if (type_kind_of(mod, fn->ret_type) == TY_VOID) {
                    (void)vfail(err, "value return in void function");
                    goto cleanup;
                }
                if (!v_pop_expect(&v, &out_head, fn->ret_type, err)) {
                    goto cleanup;
                }
                if (out_head != -1) {
                    (void)vfail(err, "stack not empty at return");
                    goto cleanup;
                }
                fallthrough = false;
            } else if (op == BC_RETURN_VOID) {
                if (type_kind_of(mod, fn->ret_type) != TY_VOID) {
                    (void)vfail(err, "void return in value function");
                    goto cleanup;
                }
                if (out_head != -1) {
                    (void)vfail(err, "stack not empty at return");
                    goto cleanup;
                }
                fallthrough = false;
            } else if (op == BC_TRAP_INTERNAL) {
                /* Traps discard the operand stack; inlined callees may trap
                 * with caller temporaries still below the inlined frame. */
                fallthrough = false;
            } else if (op == BC_THROW) {
                if (!v_pop_expect(&v, &out_head, (TypeId)ins->operand, err)) {
                    goto cleanup;
                }
            } else if (op == BC_EXC_CHECK) {
                has_target = true;
                target = ins->operand;
                reset_target = true;
            } else if (op == BC_EXC_TAKE) {
                /* pending exception is stored directly into a local slot */
            } else if (op == BC_ZERO) {
                if (!v_push(&v, &out_head, (TypeId)ins->operand)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else {
                (void)vfail(err, "unknown opcode");
                goto cleanup;
            }

            if (has_target) {
                if (!ss_seed(&v, &ss, target,
                             reset_target ? -1 : out_head, err)) {
                    goto cleanup;
                }
            }
            if (fallthrough) {
                if (cur + 1u >= fn->code_len) {
                    (void)vfail(err, "fallthrough past end of function");
                    goto cleanup;
                }
                if (!ss_seed(&v, &ss, cur + 1u, out_head, err)) {
                    goto cleanup;
                }
            }
        }
        {
            while (unseen < fn->code_len && ss.visited[unseen]) {
                unseen++;
            }
            if (unseen == fn->code_len) {
                break;
            }
            if (!ss_seed(&v, &ss, unseen, -1, err)) {
                goto cleanup;
            }
        }
    }
    ok = true;

cleanup:
    free(v.nodes);
    free(ss.heads);
    free(ss.visited);
    free(ss.work);
    return ok;
}

static uint8_t op_required_proof(BcOp op) {
    switch (op) {
    case BC_NEG_I32: case BC_NEG_I64:
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
        return BC_PROOF_OVERFLOW;
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_DIV_U64: case BC_MOD_U64:
        return BC_PROOF_DIV;
    default:
        return 0u;
    }
}

static bool verify_proofs(const BcModule *mod, const BcFunction *fn,
                          const char **err) {
    uint32_t pc;
    bool needed = false;
    uint8_t *flags = NULL;
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        if (op == BC_ARRAY_GET_NC || op == BC_ARRAY_SET_LOCAL_NC ||
            (op_required_proof(op) != 0u &&
             (ins->operand & BC_OPF_NOCHECK) != 0)) {
            needed = true;
            break;
        }
    }
    if (!needed) {
        return true;
    }
    if (!bc_analyze_checks(mod, fn, &flags, err)) {
        return false;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        uint8_t need = 0u;
        if (op == BC_ARRAY_GET_NC || op == BC_ARRAY_SET_LOCAL_NC) {
            need = BC_PROOF_BOUNDS;
        } else if (op_required_proof(op) != 0u &&
                   (ins->operand & BC_OPF_NOCHECK) != 0) {
            need = op_required_proof(op);
        }
        if (need != 0u && (flags == NULL || (flags[pc] & need) == 0u)) {
            free(flags);
            return vfail(err, "unproven check elision");
        }
    }
    free(flags);
    return true;
}

bool bc_verify_except(const BcModule *mod, bool require_main,
                      const bool *unchanged, const char **err) {
    uint32_t i;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    if (mod == NULL) {
        return vfail(err, "null module");
    }
    if (mod->nfuncs == 0 || mod->funcs == NULL) {
        if (!require_main && mod != NULL && mod->nfuncs == 0) {
            return true;
        }
        return vfail(err, "module has no functions");
    }
    if (mod->main_index >= mod->nfuncs) {
        return vfail(err, "main index out of range");
    }
    if (mod->init_index != UINT32_MAX &&
        (mod->init_index >= mod->nfuncs ||
         (mod->funcs[mod->init_index].flags & BC_FUNC_EXTERN) != 0 ||
         mod->funcs[mod->init_index].nparams != 0 ||
         mod->funcs[mod->init_index].ret_type != (TypeId)TID_VOID)) {
        return vfail(err, "invalid init function index");
    }
    if (mod->fini_index != UINT32_MAX &&
        (mod->fini_index >= mod->nfuncs ||
         (mod->funcs[mod->fini_index].flags & BC_FUNC_EXTERN) != 0 ||
         mod->funcs[mod->fini_index].nparams != 0 ||
         mod->funcs[mod->fini_index].ret_type != (TypeId)TID_VOID)) {
        return vfail(err, "invalid fini function index");
    }
    if (mod->nstrings > 0 && mod->strings == NULL) {
        return vfail(err, "missing string table");
    }
    for (i = 0; i < mod->nstrings; i++) {
        if (mod->strings[i].len > BC_MAX_STRING_LEN) {
            return vfail(err, "string constant exceeds limit");
        }
        if (mod->strings[i].len > 0 && mod->strings[i].data == NULL) {
            return vfail(err, "missing string constant data");
        }
    }
    if (!validate_types(mod, err)) {
        return false;
    }
    if (!validate_globals(mod, err)) {
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if ((unchanged == NULL || !unchanged[i]) &&
            !validate_function_shape(mod, i, err)) {
            return false;
        }
    }
    if (require_main) {
        const BcFunction *main_fn = &mod->funcs[mod->main_index];
        if ((main_fn->flags & (BC_FUNC_EXTERN | BC_FUNC_EXPORT)) != 0 ||
            main_fn->ret_type != TID_I32 || main_fn->nparams != 0) {
            return vfail(err, "invalid main signature in module");
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if ((mod->funcs[i].flags & BC_FUNC_EXTERN) != 0 ||
            (unchanged != NULL && unchanged[i])) {
            continue;
        }
        if (!verify_cfg(mod, &mod->funcs[i], err)) {
            return false;
        }
        if (!verify_proofs(mod, &mod->funcs[i], err)) {
            return false;
        }
    }
    return true;
}

bool bc_verify(const BcModule *mod, const char **err) {
    return bc_verify_except(mod, true, NULL, err);
}

bool bc_verify_library(const BcModule *mod, const char **err) {
    return bc_verify_except(mod, false, NULL, err);
}
