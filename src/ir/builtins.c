#include "ir/builtins.h"

#include <string.h>

static bool handle_kind_valid(const BcModule *mod, TypeId h, TypeKind *out_kind,
                              TypeId *out_payload) {
    const BcTypeDef *td;
    TypeKind k;
    if (h == TID_CHAN) {
        *out_kind = TY_CHAN;
        *out_payload = TID_I64;
        return true;
    }
    if (h == TID_ATOMIC) {
        *out_kind = TY_ATOMIC;
        *out_payload = TID_I64;
        return true;
    }
    if (h == TID_MUTEX) {
        *out_kind = TY_MUTEX;
        *out_payload = TID_INVALID;
        return true;
    }
    if (mod == NULL || (size_t)h >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[h];
    k = (TypeKind)td->kind;
    if (k != TY_CHAN && k != TY_MUTEX && k != TY_ATOMIC) {
        return false;
    }
    if (k == TY_MUTEX) {
        if (td->base == 0 || td->base >= mod->ntypes) {
            return false;
        }
    } else if (td->base == 0 || td->base >= mod->ntypes) {
        return false;
    }
    *out_kind = k;
    *out_payload = td->base;
    return true;
}

TypeId bc_handle_payload(const BcModule *mod, TypeId h) {
    TypeKind k;
    TypeId payload;
    if (!handle_kind_valid(mod, h, &k, &payload)) {
        return TID_INVALID;
    }
    return payload;
}

bool bc_builtin_skips_ordering_arg(uint32_t bid) {
    switch ((BuiltinId)bid) {
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
    case BI_ATOMIC_FENCE_ORD:
        return true;
    default:
        return false;
    }
}

bool bc_builtin_is_generic_shape(uint32_t bid) {
    switch ((BuiltinId)bid) {
    case BI_CHAN_CREATE:
    case BI_CHAN_SEND:
    case BI_CHAN_RECV:
    case BI_CHAN_CLOSE:
    case BI_CHAN_TRY_SEND:
    case BI_CHAN_TRY_RECV:
    case BI_CHAN_IS_CLOSED:
    case BI_MUTEX_CREATE:
    case BI_MUTEX_LOCK:
    case BI_MUTEX_UNLOCK:
    case BI_MUTEX_GET:
    case BI_MUTEX_SWAP:
    case BI_ATOMIC_CREATE:
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
    case BI_ATOMIC_FENCE_ORD:
    case BI_ATOMIC_WAIT:
    case BI_ATOMIC_WAKE_ONE:
    case BI_ATOMIC_WAKE_ALL:
    case BI_RAW_ALLOC:
    case BI_RAW_FREE:
    case BI_PTR_ADDR:
    case BI_PTR_FROM_ADDR:
    case BI_PTR_ATOMIC_LOAD:
    case BI_PTR_ATOMIC_STORE:
    case BI_PTR_ATOMIC_CAS:
    case BI_PTR_ATOMIC_ADD:
        return true;
    default:
        return false;
    }
}

static bool ptr_i64_valid(const BcModule *mod, TypeId h) {
    const BcTypeDef *td;
    if (h == TID_INVALID || mod == NULL || (size_t)h >= (size_t)mod->ntypes) {
        return false;
    }
    td = &mod->types[h];
    if (td->kind != (uint32_t)TY_PTR_MUT && td->kind != (uint32_t)TY_PTR) {
        return false;
    }
    return td->base == TID_I64;
}

static bool order_allowed(BuiltinId bid, uint32_t aux) {
    switch (bid) {
    case BI_ATOMIC_LOAD_ORD:
        return aux == 0u || aux == 1u || aux == 4u;
    case BI_ATOMIC_STORE_ORD:
        return aux == 0u || aux == 2u || aux == 4u;
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
        return aux <= 4u;
    case BI_ATOMIC_FENCE_ORD:
        return aux >= 1u && aux <= 4u;
    default:
        return false;
    }
}

bool bc_builtin_imm_valid(const BcModule *mod, uint32_t bid, uint64_t imm) {
    BuiltinId b = (BuiltinId)bid;
    TypeId h;
    TypeId payload;
    TypeKind hk;
    if (bid >= (uint32_t)BI_COUNT) {
        return false;
    }
    if (b == BI_BUF_FREE) {
        return imm <= 1u; /* 1: release the handle too */
    }
    if (!bc_builtin_is_generic_shape(bid)) {
        return imm == 0u;
    }
    if (b == BI_ATOMIC_FENCE_ORD) {
        return BC_BUILTIN_IMM_H(imm) == 0u &&
               order_allowed(b, BC_BUILTIN_IMM_AUX(imm));
    }
    if (b == BI_RAW_ALLOC || b == BI_RAW_FREE || b == BI_PTR_ADDR ||
        b == BI_PTR_FROM_ADDR || b == BI_PTR_ATOMIC_LOAD ||
        b == BI_PTR_ATOMIC_STORE || b == BI_PTR_ATOMIC_CAS ||
        b == BI_PTR_ATOMIC_ADD) {
        return ptr_i64_valid(mod, BC_BUILTIN_IMM_H(imm)) &&
               BC_BUILTIN_IMM_AUX(imm) == 0u;
    }
    h = BC_BUILTIN_IMM_H(imm);
    if (!handle_kind_valid(mod, h, &hk, &payload)) {
        return false;
    }
    switch (b) {
    case BI_CHAN_CREATE:
    case BI_CHAN_SEND:
    case BI_CHAN_RECV:
    case BI_CHAN_CLOSE:
    case BI_CHAN_TRY_SEND:
    case BI_CHAN_TRY_RECV:
    case BI_CHAN_IS_CLOSED:
        return hk == TY_CHAN && BC_BUILTIN_IMM_AUX(imm) == 0u;
    case BI_MUTEX_CREATE:
    case BI_MUTEX_LOCK:
    case BI_MUTEX_UNLOCK:
    case BI_MUTEX_GET:
    case BI_MUTEX_SWAP:
        return hk == TY_MUTEX && BC_BUILTIN_IMM_AUX(imm) == 0u;
    case BI_ATOMIC_CREATE:
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_WAIT:
    case BI_ATOMIC_WAKE_ONE:
    case BI_ATOMIC_WAKE_ALL:
        return hk == TY_ATOMIC && payload != TID_INVALID &&
               BC_BUILTIN_IMM_AUX(imm) == 0u;
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
        return hk == TY_ATOMIC && payload != TID_INVALID &&
               order_allowed(b, BC_BUILTIN_IMM_AUX(imm));
    default:
        return false;
    }
}

bool bc_builtin_shape(const BcModule *mod, uint32_t bid, uint64_t imm,
                      uint32_t *nparams, TypeId *ret_type) {
    BuiltinId b = (BuiltinId)bid;
    TypeKind hk = TY_VOID;
    TypeId h = BC_BUILTIN_IMM_H(imm);
    TypeId t = TID_INVALID;
    if (bid >= (uint32_t)BI_COUNT) {
        return false;
    }
    if (!bc_builtin_is_generic_shape(bid)) {
        *nparams = SEMA_BUILTINS[bid].nparams;
        *ret_type = SEMA_BUILTINS[bid].return_type;
        return true;
    }
    if (b == BI_ATOMIC_FENCE_ORD) {
        *nparams = 0;
        *ret_type = TID_VOID;
        return true;
    }
    switch (b) {
    case BI_RAW_ALLOC:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 1;
        *ret_type = h;
        return true;
    case BI_RAW_FREE:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 1;
        *ret_type = TID_VOID;
        return true;
    case BI_PTR_ADDR:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 1;
        *ret_type = TID_U64;
        return true;
    case BI_PTR_FROM_ADDR:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 1;
        *ret_type = h;
        return true;
    case BI_PTR_ATOMIC_LOAD:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 1;
        *ret_type = TID_I64;
        return true;
    case BI_PTR_ATOMIC_STORE:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 2;
        *ret_type = TID_VOID;
        return true;
    case BI_PTR_ATOMIC_CAS:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 3;
        *ret_type = TID_I64;
        return true;
    case BI_PTR_ATOMIC_ADD:
        if (!ptr_i64_valid(mod, h)) return false;
        *nparams = 2;
        *ret_type = TID_I64;
        return true;
    default:
        break;
    }
    if (!handle_kind_valid(mod, h, &hk, &t)) {
        return false;
    }
    switch (b) {
    case BI_CHAN_CREATE:
        if (hk != TY_CHAN) return false;
        *nparams = 1;
        *ret_type = h;
        return true;
    case BI_CHAN_SEND:
    case BI_CHAN_TRY_SEND:
        if (hk != TY_CHAN) return false;
        *nparams = 2;
        *ret_type = TID_BOOL;
        return true;
    case BI_CHAN_RECV:
    case BI_CHAN_TRY_RECV:
        if (hk != TY_CHAN) return false;
        *nparams = 2;
        *ret_type = TID_BOOL;
        return true;
    case BI_CHAN_CLOSE:
        if (hk != TY_CHAN) return false;
        *nparams = 1;
        *ret_type = TID_VOID;
        return true;
    case BI_CHAN_IS_CLOSED:
        if (hk != TY_CHAN) return false;
        *nparams = 1;
        *ret_type = TID_BOOL;
        return true;
    case BI_MUTEX_CREATE:
        if (hk != TY_MUTEX) return false;
        *nparams = (h == TID_MUTEX) ? 0u : 1u;
        *ret_type = h;
        return true;
    case BI_MUTEX_LOCK:
    case BI_MUTEX_UNLOCK:
        if (hk != TY_MUTEX) return false;
        *nparams = 1;
        *ret_type = TID_VOID;
        return true;
    case BI_MUTEX_GET:
        if (hk != TY_MUTEX || h == TID_MUTEX) return false;
        *nparams = 2;
        *ret_type = TID_VOID;
        return true;
    case BI_MUTEX_SWAP:
        if (hk != TY_MUTEX || h == TID_MUTEX) return false;
        *nparams = 2;
        *ret_type = t;
        return true;
    case BI_ATOMIC_CREATE:
        if (hk != TY_ATOMIC) return false;
        *nparams = 1;
        *ret_type = h;
        return true;
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_LOAD_ORD:
        if (hk != TY_ATOMIC) return false;
        *nparams = 1;
        *ret_type = t;
        return true;
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_STORE_ORD:
        if (hk != TY_ATOMIC) return false;
        *nparams = 2;
        *ret_type = TID_VOID;
        return true;
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_ADD_ORD:
        if (hk != TY_ATOMIC) return false;
        *nparams = 2;
        *ret_type = t;
        return true;
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_CAS_ORD:
        if (hk != TY_ATOMIC) return false;
        *nparams = 3;
        *ret_type = t;
        return true;
    case BI_ATOMIC_WAIT:
        if (hk != TY_ATOMIC) return false;
        *nparams = 3;
        *ret_type = TID_BOOL;
        return true;
    case BI_ATOMIC_WAKE_ONE:
    case BI_ATOMIC_WAKE_ALL:
        if (hk != TY_ATOMIC) return false;
        *nparams = 1;
        *ret_type = TID_VOID;
        return true;
    default:
        return false;
    }
}

bool bc_builtin_param(const BcModule *mod, uint32_t bid, uint64_t imm,
                      uint32_t index, BcBuiltinParam *out) {
    BuiltinId b = (BuiltinId)bid;
    TypeKind hk = TY_VOID;
    TypeId h = BC_BUILTIN_IMM_H(imm);
    TypeId t = TID_INVALID;
    out->is_ref = false;
    out->is_mut = false;
    if (!bc_builtin_is_generic_shape(bid)) {
        const BuiltinSig *sig = &SEMA_BUILTINS[bid];
        if (index >= sig->nparams) {
            return false;
        }
        out->type = sig->params[index].type;
        out->is_ref = sig->params[index].is_ref;
        out->is_mut = sig->params[index].is_mut;
        return true;
    }
    if (b == BI_ATOMIC_FENCE_ORD) {
        return false;
    }
    if (b == BI_RAW_ALLOC) {
        if (!ptr_i64_valid(mod, h)) return false;
        if (index == 0) { out->type = TID_I64; return true; }
        return false;
    }
    if (b == BI_RAW_FREE || b == BI_PTR_ADDR) {
        if (!ptr_i64_valid(mod, h)) return false;
        if (index == 0) { out->type = h; return true; }
        return false;
    }
    if (b == BI_PTR_FROM_ADDR) {
        if (!ptr_i64_valid(mod, h)) return false;
        if (index == 0) { out->type = TID_U64; return true; }
        return false;
    }
    if (b == BI_PTR_ATOMIC_LOAD) {
        if (!ptr_i64_valid(mod, h)) return false;
        if (index == 0) { out->type = h; return true; }
        return false;
    }
    if (b == BI_PTR_ATOMIC_STORE || b == BI_PTR_ATOMIC_ADD) {
        if (!ptr_i64_valid(mod, h)) return false;
        if (index == 0) { out->type = h; return true; }
        if (index == 1) { out->type = TID_I64; return true; }
        return false;
    }
    if (b == BI_PTR_ATOMIC_CAS) {
        if (!ptr_i64_valid(mod, h)) return false;
        if (index == 0) { out->type = h; return true; }
        if (index == 1 || index == 2) { out->type = TID_I64; return true; }
        return false;
    }
    if (!handle_kind_valid(mod, h, &hk, &t)) {
        return false;
    }
    switch (b) {
    case BI_CHAN_CREATE:
        if (index == 0) { out->type = TID_I32; return hk == TY_CHAN; }
        return false;
    case BI_MUTEX_CREATE:
        if (h == TID_MUTEX) return false;
        if (index == 0) { out->type = t; return hk == TY_MUTEX; }
        return false;
    case BI_CHAN_SEND:
    case BI_CHAN_TRY_SEND:
    case BI_MUTEX_SWAP:
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_ADD_ORD:
        if (index == 0) { out->type = h; return true; }
        if (index == 1) { out->type = t; return true; }
        return false;
    case BI_CHAN_RECV:
    case BI_CHAN_TRY_RECV:
    case BI_MUTEX_GET:
        if (index == 0) { out->type = h; return true; }
        if (index == 1) {
            out->type = t;
            out->is_ref = true;
            out->is_mut = true;
            return true;
        }
        return false;
    case BI_CHAN_CLOSE:
    case BI_CHAN_IS_CLOSED:
    case BI_MUTEX_LOCK:
    case BI_MUTEX_UNLOCK:
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_WAKE_ONE:
    case BI_ATOMIC_WAKE_ALL:
        if (index == 0) { out->type = h; return true; }
        return false;
    case BI_ATOMIC_CREATE:
        if (index == 0) { out->type = t; return true; }
        return false;
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_CAS_ORD:
        if (index == 0) { out->type = h; return true; }
        if (index == 1 || index == 2) { out->type = t; return true; }
        return false;
    case BI_ATOMIC_WAIT:
        if (index == 0) { out->type = h; return true; }
        if (index == 1) { out->type = t; return true; }
        if (index == 2) { out->type = TID_I64; return true; }
        return false;
    default:
        return false;
    }
}
