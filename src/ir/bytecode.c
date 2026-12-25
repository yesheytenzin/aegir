#include "ir/bytecode.h"

#include <stdlib.h>
#include <string.h>

#include "common/util.h"

static const char *const OP_NAMES[BC_OP_COUNT] = {
    "nop",
    "push_i32",
    "push_i64",
    "push_u32",
    "push_u64",
    "push_bool",
    "push_str",
    "load",
    "store",
    "pop",
    "neg_i32",
    "neg_i64",
    "not_bool",
    "add_i32",
    "add_i64",
    "add_u32",
    "add_u64",
    "sub_i32",
    "sub_i64",
    "sub_u32",
    "sub_u64",
    "mul_i32",
    "mul_i64",
    "mul_u32",
    "mul_u64",
    "div_i32",
    "div_i64",
    "div_u32",
    "div_u64",
    "mod_i32",
    "mod_i64",
    "mod_u32",
    "mod_u64",
    "eq_i32",
    "eq_i64",
    "eq_u32",
    "eq_u64",
    "eq_bool",
    "ne_i32",
    "ne_i64",
    "ne_u32",
    "ne_u64",
    "ne_bool",
    "lt_i32",
    "lt_i64",
    "lt_u32",
    "lt_u64",
    "le_i32",
    "le_i64",
    "le_u32",
    "le_u64",
    "gt_i32",
    "gt_i64",
    "gt_u32",
    "gt_u64",
    "ge_i32",
    "ge_i64",
    "ge_u32",
    "ge_u64",
    "jmp",
    "jmp_if_false",
    "jmp_if_true",
    "call",
    "call_builtin",
    "return_value",
    "return_void",
    "trap_internal",
    "struct_new",
    "enum_new",
    "field_get",
    "field_set",
    "enum_tag",
    "enum_payload",
    "make_ref",
    "deref_load",
    "deref_store",
    "cast",
    "field_set_local",
    "field_set_ref",
    "spawn",
    "contract_check",
    "eq_str",
    "ne_str",
    "array_new",
    "array_get",
    "array_set_local",
    "slot_load",
    "slot_store",
    "array_get_nc",
    "array_set_local_nc",
    "slot_get_opt",
    "slot_try_push",
    "and_i32",
    "and_i64",
    "and_u32",
    "and_u64",
    "or_i32",
    "or_i64",
    "or_u32",
    "or_u64",
    "xor_i32",
    "xor_i64",
    "xor_u32",
    "xor_u64",
    "shl_i32",
    "shl_i64",
    "shl_u32",
    "shl_u64",
    "shr_i32",
    "shr_i64",
    "shr_u32",
    "shr_u64",
    "bitnot_i32",
    "bitnot_i64",
    "bitnot_u32",
    "bitnot_u64",
    "push_f32",
    "push_f64",
    "neg_f32",
    "neg_f64",
    "add_f32",
    "sub_f32",
    "mul_f32",
    "div_f32",
    "add_f64",
    "sub_f64",
    "mul_f64",
    "div_f64",
    "eq_f32",
    "ne_f32",
    "lt_f32",
    "le_f32",
    "gt_f32",
    "ge_f32",
    "eq_f64",
    "ne_f64",
    "lt_f64",
    "le_f64",
    "gt_f64",
    "ge_f64",
    "str_get",
    "lt_str",
    "le_str",
    "gt_str",
    "ge_str",
    "str_from",
    "global_load",
    "global_store",
    "make_global_ref",
    "make_slice",
    "slice_new",
    "slice_get",
    "slice_set",
    "slice_range",
    "slice_len",
    "ptr_null",
    "ptr_add",
    "ptr_sub",
    "throw",
    "exc_check",
    "exc_take",
    "zero",
    "scope_enter",
    "scope_exit",
    "scope_track",
    "select_begin",
    "select_arm",
    "select_run",
    "push_fn",
    "call_indirect",
    "make_closure",
    "call_fn",
    "slot_ref",
    "field_ref",
    "slot_reserve",
    "box_free",
    "box_nonnull",
    "str_retain",
    "str_release",
};

const char *bc_op_name(BcOp op) {
    if ((unsigned)op >= (unsigned)BC_OP_COUNT) {
        return "unknown";
    }
    return OP_NAMES[op];
}

void bc_module_init(BcModule *mod) {
    memset(mod, 0, sizeof(*mod));
    mod->init_index = UINT32_MAX;
    mod->fini_index = UINT32_MAX;
}

void bc_buffer_free(BcBuffer *buf) {
    free(buf->data);
    buf->data = NULL;
    buf->len = 0;
}

void bc_module_destroy(BcModule *mod) {
    uint32_t i;
    if (mod == NULL) {
        return;
    }
    if (mod->strings != NULL) {
        for (i = 0; i < mod->nstrings; i++) {
            free(mod->strings[i].data);
        }
    }
    free(mod->strings);
    if (mod->types != NULL) {
        for (i = 0; i < mod->ntypes; i++) {
            uint32_t vi;
            free(mod->types[i].field_types);
            if (mod->types[i].variants != NULL) {
                for (vi = 0; vi < mod->types[i].nvariants; vi++) {
                    free(mod->types[i].variants[vi].field_types);
                }
            }
            free(mod->types[i].variants);
            free(mod->types[i].name);
        }
    }
    free(mod->types);
    free(mod->globals);
    if (mod->funcs != NULL) {
        for (i = 0; i < mod->nfuncs; i++) {
            free(mod->funcs[i].name);
            free(mod->funcs[i].local_types);
            free(mod->funcs[i].code);
        }
    }
    free(mod->funcs);
    free(mod->ref_types);
    memset(mod, 0, sizeof(*mod));
}

void bc_module_index_types(BcModule *mod) {
    size_t n = (size_t)mod->ntypes * 2u;
    size_t slot;
    uint32_t i;
    free(mod->ref_types);
    mod->nref_types = 0;
    mod->ref_types = (TypeId *)malloc((n == 0 ? 1u : n) * sizeof(TypeId));
    if (mod->ref_types == NULL) {
        return;
    }
    for (slot = 0; slot < n; slot++) {
        mod->ref_types[slot] = TID_INVALID;
    }
    for (i = mod->ntypes; i-- > 0;) {
        const BcTypeDef *td = &mod->types[i];
        if ((td->kind == (uint32_t)TY_REF_SHARED ||
             td->kind == (uint32_t)TY_REF_MUT) && td->base < mod->ntypes) {
            slot = (size_t)td->base * 2u +
                   (td->kind == (uint32_t)TY_REF_MUT ? 1u : 0u);
            mod->ref_types[slot] = (TypeId)i;
        }
    }
    mod->nref_types = mod->ntypes;
}

TypeId bc_ref_type(const BcModule *mod, TypeId base, bool is_mut) {
    uint32_t want = is_mut ? (uint32_t)TY_REF_MUT : (uint32_t)TY_REF_SHARED;
    uint32_t i;
    if (mod->ref_types != NULL && mod->nref_types == mod->ntypes &&
        base < mod->ntypes) {
        return mod->ref_types[(size_t)base * 2u + (is_mut ? 1u : 0u)];
    }
    for (i = 0; i < mod->ntypes; i++) {
        if (mod->types[i].kind == want && mod->types[i].base == base) {
            return (TypeId)i;
        }
    }
    return TID_INVALID;
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_u64(uint8_t *p, uint64_t v) {
    unsigned i;
    for (i = 0; i < 8; i++) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p) {
    uint64_t v = 0;
    unsigned i;
    for (i = 0; i < 8; i++) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

typedef struct EncBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
} EncBuf;

static bool enc_reserve(EncBuf *b, size_t extra, const char **err) {
    size_t need;
    size_t new_cap;
    uint8_t *tmp;
    if (util_add_overflow(b->len, extra, &need)) {
        *err = "encoded module size overflow";
        return false;
    }
    if (need <= b->cap) {
        return true;
    }
    new_cap = b->cap == 0 ? 256 : b->cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = need;
            break;
        }
        new_cap *= 2;
    }
    tmp = (uint8_t *)realloc(b->data, new_cap);
    if (tmp == NULL) {
        *err = "out of memory while encoding";
        return false;
    }
    b->data = tmp;
    b->cap = new_cap;
    return true;
}

static bool enc_bytes(EncBuf *b, const void *data, size_t len,
                      const char **err) {
    if (!enc_reserve(b, len, err)) {
        return false;
    }
    if (len > 0) {
        memcpy(b->data + b->len, data, len);
    }
    b->len += len;
    return true;
}

static bool enc_u32(EncBuf *b, uint32_t v, const char **err) {
    uint8_t tmp[4];
    put_u32(tmp, v);
    return enc_bytes(b, tmp, sizeof(tmp), err);
}

bool bc_encode(const BcModule *mod, BcBuffer *out, const char **err) {
    EncBuf b;
    uint32_t i;
    const char *dummy = NULL;

    if (err == NULL) {
        err = &dummy;
    }
    out->data = NULL;
    out->len = 0;
    memset(&b, 0, sizeof(b));
    *err = NULL;

    if (mod == NULL ||
        (mod->nstrings > 0 && mod->strings == NULL) ||
        (mod->ntypes > 0 && mod->types == NULL) ||
        (mod->nglobals > 0 && mod->globals == NULL) ||
        (mod->nfuncs > 0 && mod->funcs == NULL)) {
        *err = "cannot encode invalid module handle";
        return false;
    }

    {
        static const uint8_t magic[4] = {'A', 'G', 'R', 'M'};
        if (!enc_bytes(&b, magic, sizeof(magic), err)) {
            goto fail;
        }
    }
    if ((mod->init_index != UINT32_MAX &&
         mod->init_index >= mod->nfuncs) ||
        (mod->fini_index != UINT32_MAX &&
         mod->fini_index >= mod->nfuncs)) {
        *err = "invalid hidden function index";
        goto fail;
    }
    if (!enc_u32(&b, BC_VERSION, err) ||
        !enc_u32(&b, mod->nstrings, err) ||
        !enc_u32(&b, mod->nfuncs, err) ||
        !enc_u32(&b, mod->main_index, err) ||
        !enc_u32(&b, mod->ntypes, err) ||
        !enc_u32(&b, mod->nglobals, err) ||
        !enc_u32(&b, mod->init_index, err) ||
        !enc_u32(&b, mod->fini_index, err)) {
        goto fail;
    }

    for (i = 0; i < mod->nstrings; i++) {
        const BcString *s = &mod->strings[i];
        if (s->len > BC_MAX_STRING_LEN ||
            (s->len > 0 && s->data == NULL)) {
            *err = "invalid string constant";
            goto fail;
        }
        if (!enc_u32(&b, s->len, err)) {
            goto fail;
        }
        if (s->len > 0 && !enc_bytes(&b, s->data, s->len, err)) {
            goto fail;
        }
    }

    for (i = 0; i < mod->ntypes; i++) {
        const BcTypeDef *td = &mod->types[i];
        uint32_t j;
        if (td->kind > (uint32_t)TY_FN) {
            *err = "invalid type kind";
            goto fail;
        }
        if (!enc_u32(&b, td->kind, err) ||
            !enc_u32(&b, td->base, err) ||
            !enc_u32(&b, td->array_len, err) ||
            !enc_u32(&b, td->nfields, err) ||
            !enc_u32(&b, td->nvariants, err)) {
            goto fail;
        }
        if (td->kind == (uint32_t)TY_STRUCT ||
            td->kind == (uint32_t)TY_FN_PTR ||
            td->kind == (uint32_t)TY_FN) {
            if (td->nfields > 0 && td->field_types == NULL) {
                *err = (td->kind == (uint32_t)TY_FN ||
                        td->kind == (uint32_t)TY_FN_PTR)
                           ? "missing function type parameters"
                           : "missing struct field types";
                goto fail;
            }
            if (td->nvariants != 0) {
                *err = "aggregate type has variants";
                goto fail;
            }
            if ((td->kind == (uint32_t)TY_FN ||
                 td->kind == (uint32_t)TY_FN_PTR) &&
                (td->base >= mod->ntypes ||
                 td->nfields > AEGIR_MAX_PARAMS)) {
                *err = "invalid function type";
                goto fail;
            }
            for (j = 0; j < td->nfields; j++) {
                if (!enc_u32(&b, (uint32_t)td->field_types[j], err)) {
                    goto fail;
                }
            }
        } else if (td->kind == (uint32_t)TY_ENUM) {
            if (td->nfields != 0) {
                *err = "enum type has fields";
                goto fail;
            }
            if (td->nvariants > 0 && td->variants == NULL) {
                *err = "missing enum variants";
                goto fail;
            }
            for (j = 0; j < td->nvariants; j++) {
                const BcVariantDef *vd = &td->variants[j];
                uint32_t k;
                if (!enc_u32(&b, vd->nfields, err)) {
                    goto fail;
                }
                if (vd->nfields > 0 && vd->field_types == NULL) {
                    *err = "missing enum payload types";
                    goto fail;
                }
                for (k = 0; k < vd->nfields; k++) {
                    if (!enc_u32(&b, (uint32_t)vd->field_types[k], err)) {
                        goto fail;
                    }
                }
            }
        } else if (td->kind == (uint32_t)TY_ARRAY) {
            if (td->nfields != 0 || td->nvariants != 0) {
                *err = "array type has fields";
                goto fail;
            }
            if (td->base >= mod->ntypes || td->array_len == 0) {
                *err = "invalid array type";
                goto fail;
            }
        } else if (td->kind == (uint32_t)TY_CTOR) {
            if (td->nvariants != 0 || td->base != 0 || td->nfields > 8u) {
                *err = "invalid type constructor entry";
                goto fail;
            }
        } else {
            if (td->nfields != 0 || td->nvariants != 0 ||
                td->array_len != 0) {
                *err = "non-aggregate type has fields";
                goto fail;
            }
            if ((td->kind == (uint32_t)TY_REF_SHARED ||
                 td->kind == (uint32_t)TY_REF_MUT ||
                 td->kind == (uint32_t)TY_SLICE_SHARED ||
                 td->kind == (uint32_t)TY_SLICE_MUT ||
                 td->kind == (uint32_t)TY_PTR ||
                 td->kind == (uint32_t)TY_PTR_MUT) &&
                td->base >= mod->ntypes) {
                *err = "reference or pointer base type out of range";
                goto fail;
            }
            if ((td->kind == (uint32_t)TY_CHAN ||
                 td->kind == (uint32_t)TY_MUTEX ||
                 td->kind == (uint32_t)TY_ATOMIC) &&
                td->base >= mod->ntypes) {
                *err = "handle payload type out of range";
                goto fail;
            }
            if (td->kind != (uint32_t)TY_CHAN &&
                td->kind != (uint32_t)TY_MUTEX &&
                td->kind != (uint32_t)TY_ATOMIC &&
                td->kind != (uint32_t)TY_REF_SHARED &&
                td->kind != (uint32_t)TY_REF_MUT &&
                td->kind != (uint32_t)TY_SLICE_SHARED &&
                td->kind != (uint32_t)TY_SLICE_MUT &&
                td->kind != (uint32_t)TY_PTR &&
                td->kind != (uint32_t)TY_PTR_MUT &&
                td->base != 0) {
                *err = "scalar type has base";
                goto fail;
            }
        }
    }

    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeKind gk;
        if ((size_t)g->type >= (size_t)mod->ntypes) {
            *err = "global type out of range";
            goto fail;
        }
        gk = (TypeKind)mod->types[g->type].kind;
        if (gk == TY_VOID || gk == TY_THREAD || gk == TY_BUF) {
            *err = "invalid global storage type";
            goto fail;
        }
        if ((gk == TY_REF_SHARED || gk == TY_REF_MUT) &&
            (mod->types[g->type].base == TID_VOID ||
             mod->types[g->type].base >= mod->ntypes)) {
            *err = "invalid reference global type";
            goto fail;
        }
        if ((g->flags & ~(BC_GLOBAL_ATOMIC | BC_GLOBAL_STATIC |
                          BC_GLOBAL_DROP | BC_GLOBAL_TLS)) != 0) {
            *err = "invalid global flags";
            goto fail;
        }
        if ((g->flags & BC_GLOBAL_TLS) != 0 &&
            ((g->flags & BC_GLOBAL_STATIC) == 0 ||
             (g->flags & (BC_GLOBAL_ATOMIC | BC_GLOBAL_DROP)) != 0 ||
             !(gk == TY_BOOL || typekind_is_integer(gk)))) {
            *err = "thread-local global flag requires static bool/integer storage";
            goto fail;
        }
        if ((g->flags & BC_GLOBAL_ATOMIC) != 0 &&
            !(gk == TY_BOOL || typekind_is_integer(gk) ||
              typekind_is_float(gk))) {
            *err = "atomic global flag requires scalar storage";
            goto fail;
        }
        if ((g->flags & BC_GLOBAL_STATIC) != 0 &&
            !(gk == TY_BOOL || typekind_is_integer(gk))) {
            *err = "static global flag requires bool/integer storage";
            goto fail;
        }
        if ((g->flags & BC_GLOBAL_STATIC) == 0 && g->init_bits != 0) {
            *err = "runtime global has static initializer";
            goto fail;
        }
        if ((g->flags & BC_GLOBAL_DROP) != 0 &&
            gk != TY_STRUCT && gk != TY_ENUM && gk != TY_ARRAY &&
            gk != TY_STR) {
            *err = "drop global flag requires struct storage";
            goto fail;
        }
        if ((gk == TY_BOOL && g->init_bits > 1u) ||
            ((gk == TY_I32 || gk == TY_U32) && g->init_bits > UINT32_MAX)) {
            *err = "global initializer out of range";
            goto fail;
        }
        if (!enc_u32(&b, (uint32_t)g->type, err) ||
            !enc_u32(&b, g->flags, err)) {
            goto fail;
        }
        {
            uint8_t imm[8];
            put_u64(imm, g->init_bits);
            if (!enc_bytes(&b, imm, sizeof(imm), err)) {
                goto fail;
            }
        }
    }

    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t j;
        if (fn->nparams > fn->local_count ||
            (fn->local_count > 0 && fn->local_types == NULL) ||
            (fn->code_len > 0 && fn->code == NULL) ||
            fn->name_len > 255u || (fn->name_len > 0 && fn->name == NULL) ||
            (fn->flags & ~(BC_FUNC_EXTERN | BC_FUNC_EXPORT)) != 0) {
            *err = "invalid function record";
            goto fail;
        }
        if ((uint64_t)fn->ret_type >= (uint64_t)mod->ntypes) {
            *err = "invalid return type";
            goto fail;
        }
        if (!enc_u32(&b, fn->name_len, err)) {
            goto fail;
        }
        if (fn->name_len > 0 && !enc_bytes(&b, fn->name, fn->name_len, err)) {
            goto fail;
        }
        if (!enc_u32(&b, fn->nparams, err) ||
            !enc_u32(&b, fn->local_count, err) ||
            !enc_u32(&b, (uint32_t)fn->ret_type, err) ||
            !enc_u32(&b, fn->flags, err) ||
            !enc_u32(&b, fn->code_len, err)) {
            goto fail;
        }
        for (j = 0; j < fn->local_count; j++) {
            if ((uint64_t)fn->local_types[j] >= (uint64_t)mod->ntypes) {
                *err = "invalid local type";
                goto fail;
            }
            if (!enc_u32(&b, (uint32_t)fn->local_types[j], err)) {
                goto fail;
            }
        }
        for (j = 0; j < fn->code_len; j++) {
            const BcInstr *ins = &fn->code[j];
            uint8_t rec[BC_INSTR_SIZE];
            memset(rec, 0, sizeof(rec));
            if ((unsigned)ins->op >= (unsigned)BC_OP_COUNT) {
                *err = "invalid instruction opcode";
                goto fail;
            }
            rec[0] = ins->op;
            put_u32(rec + 4, ins->operand);
            put_u64(rec + 8, ins->imm);
            put_u32(rec + 16, ins->line);
            put_u32(rec + 20, ins->col);
            if (!enc_bytes(&b, rec, sizeof(rec), err)) {
                goto fail;
            }
        }
    }

    out->data = b.data;
    out->len = b.len;
    return true;

fail:
    free(b.data);
    return false;
}

typedef struct DecBuf {
    const uint8_t *data;
    size_t len;
    size_t off;
} DecBuf;

static bool dec_need(const DecBuf *b, size_t n, const char **err) {
    if (n > b->len - b->off) {
        *err = "truncated bytecode";
        return false;
    }
    return true;
}

static bool dec_u32(DecBuf *b, uint32_t *out, const char **err) {
    if (!dec_need(b, 4, err)) {
        return false;
    }
    *out = get_u32(b->data + b->off);
    b->off += 4;
    return true;
}

static bool dec_bytes(DecBuf *b, size_t n, const uint8_t **out,
                      const char **err) {
    if (!dec_need(b, n, err)) {
        return false;
    }
    *out = b->data + b->off;
    b->off += n;
    return true;
}

bool bc_decode(const uint8_t *data, size_t len, BcModule *out, const char **err) {
    DecBuf b;
    static const uint8_t magic[4] = {'A', 'G', 'R', 'M'};
    uint32_t version;
    uint32_t i;
    const char *dummy = NULL;

    if (err == NULL) {
        err = &dummy;
    }
    bc_module_init(out);
    *err = NULL;
    if (data == NULL && len > 0) {
        *err = "null bytecode buffer";
        return false;
    }
    b.data = data;
    b.len = len;
    b.off = 0;

    if (!dec_need(&b, BC_HEADER_SIZE, err)) {
        return false;
    }
    if (memcmp(data, magic, sizeof(magic)) != 0) {
        *err = "bad bytecode magic";
        return false;
    }
    b.off = 4;
    if (!dec_u32(&b, &version, err)) {
        goto fail;
    }
    if (version != BC_VERSION) {
        *err = "unsupported bytecode version";
        goto fail;
    }
    if (!dec_u32(&b, &out->nstrings, err) ||
        !dec_u32(&b, &out->nfuncs, err) ||
        !dec_u32(&b, &out->main_index, err) ||
        !dec_u32(&b, &out->ntypes, err) ||
        !dec_u32(&b, &out->nglobals, err) ||
        !dec_u32(&b, &out->init_index, err) ||
        !dec_u32(&b, &out->fini_index, err)) {
        goto fail;
    }

    {
        size_t rem = b.len - b.off;
        if ((size_t)out->nstrings > rem / 4u) {
            *err = "string count exceeds input";
            goto fail;
        }
        if ((size_t)out->ntypes > rem / 16u) {
            *err = "type count exceeds input";
            goto fail;
        }
        if ((size_t)out->nfuncs > rem / 16u) {
            *err = "function count exceeds input";
            goto fail;
        }
        if ((size_t)out->nglobals > rem / 16u) {
            *err = "global count exceeds input";
            goto fail;
        }
    }

    if (out->nstrings > 0) {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)out->nstrings, sizeof(BcString),
                              &bytes)) {
            *err = "string table size overflow";
            goto fail;
        }
        out->strings = (BcString *)calloc(1, bytes);
        if (out->strings == NULL) {
            *err = "out of memory decoding strings";
            goto fail;
        }
    }
    for (i = 0; i < out->nstrings; i++) {
        uint32_t slen;
        const uint8_t *sdata;
        if (!dec_u32(&b, &slen, err)) {
            goto fail;
        }
        if (slen > BC_MAX_STRING_LEN) {
            *err = "string constant exceeds limit";
            goto fail;
        }
        if (!dec_need(&b, (size_t)slen, err)) {
            goto fail;
        }
        if (!dec_bytes(&b, (size_t)slen, &sdata, err)) {
            goto fail;
        }
        out->strings[i].len = slen;
        if (slen > 0) {
            out->strings[i].data = (uint8_t *)malloc((size_t)slen);
            if (out->strings[i].data == NULL) {
                *err = "out of memory decoding string";
                goto fail;
            }
            memcpy(out->strings[i].data, sdata, (size_t)slen);
        }
    }

    if (out->ntypes > 0) {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)out->ntypes, sizeof(BcTypeDef),
                              &bytes)) {
            *err = "type table size overflow";
            goto fail;
        }
        out->types = (BcTypeDef *)calloc(1, bytes);
        if (out->types == NULL) {
            *err = "out of memory decoding types";
            goto fail;
        }
    }
    for (i = 0; i < out->ntypes; i++) {
        BcTypeDef *td = &out->types[i];
        uint32_t j;
        if (!dec_u32(&b, &td->kind, err) ||
            !dec_u32(&b, &td->base, err) ||
            !dec_u32(&b, &td->array_len, err) ||
            !dec_u32(&b, &td->nfields, err) ||
            !dec_u32(&b, &td->nvariants, err)) {
            goto fail;
        }
        if (td->kind > (uint32_t)TY_FN) {
            *err = "invalid type kind";
            goto fail;
        }
        if (td->kind == (uint32_t)TY_ARRAY) {
            if (td->base >= out->ntypes || td->array_len == 0 ||
                td->nfields != 0 || td->nvariants != 0) {
                *err = "invalid array type";
                goto fail;
            }
        } else if (td->kind == (uint32_t)TY_CTOR) {
            if (td->nvariants != 0 || td->base != 0 || td->nfields > 8u) {
                *err = "invalid type constructor entry";
                goto fail;
            }
        } else if (td->array_len != 0) {
            *err = "unexpected array length";
            goto fail;
        }
        if ((td->kind == (uint32_t)TY_CHAN ||
             td->kind == (uint32_t)TY_MUTEX ||
             td->kind == (uint32_t)TY_ATOMIC) &&
            td->base >= out->ntypes) {
            *err = "handle payload type out of range";
            goto fail;
        }
        if (td->kind == (uint32_t)TY_STRUCT ||
            td->kind == (uint32_t)TY_FN_PTR ||
            td->kind == (uint32_t)TY_FN) {
            if ((size_t)td->nfields > (b.len - b.off) / 4u) {
                *err = "aggregate fields exceed input";
                goto fail;
            }
            if ((td->kind == (uint32_t)TY_FN ||
                 td->kind == (uint32_t)TY_FN_PTR) &&
                (td->base >= out->ntypes ||
                 td->nfields > AEGIR_MAX_PARAMS ||
                 td->nvariants != 0)) {
                *err = "invalid function type";
                goto fail;
            }
            if (td->nfields > 0) {
                size_t bytes = 0;
                if (util_mul_overflow((size_t)td->nfields, sizeof(TypeId),
                                      &bytes)) {
                    *err = "struct field table overflow";
                    goto fail;
                }
                td->field_types = (TypeId *)malloc(bytes);
                if (td->field_types == NULL) {
                    *err = "out of memory decoding struct fields";
                    goto fail;
                }
                for (j = 0; j < td->nfields; j++) {
                    uint32_t raw;
                    if (!dec_u32(&b, &raw, err)) {
                        goto fail;
                    }
                    td->field_types[j] = (TypeId)raw;
                }
            }
        } else if (td->kind == (uint32_t)TY_ENUM) {
            if ((size_t)td->nvariants > (b.len - b.off) / 4u) {
                *err = "enum variants exceed input";
                goto fail;
            }
            if (td->nvariants > 0) {
                size_t bytes = 0;
                if (util_mul_overflow((size_t)td->nvariants,
                                      sizeof(BcVariantDef), &bytes)) {
                    *err = "enum variant table overflow";
                    goto fail;
                }
                td->variants = (BcVariantDef *)calloc(1, bytes);
                if (td->variants == NULL) {
                    *err = "out of memory decoding enum variants";
                    goto fail;
                }
                for (j = 0; j < td->nvariants; j++) {
                    BcVariantDef *vd = &td->variants[j];
                    uint32_t k;
                    if (!dec_u32(&b, &vd->nfields, err)) {
                        goto fail;
                    }
                    if ((size_t)vd->nfields > (b.len - b.off) / 4u) {
                        *err = "enum payload exceeds input";
                        goto fail;
                    }
                    if (vd->nfields > 0) {
                        size_t pbytes = 0;
                        if (util_mul_overflow((size_t)vd->nfields,
                                              sizeof(TypeId), &pbytes)) {
                            *err = "enum payload table overflow";
                            goto fail;
                        }
                        vd->field_types = (TypeId *)malloc(pbytes);
                        if (vd->field_types == NULL) {
                            *err = "out of memory decoding enum payload";
                            goto fail;
                        }
                        for (k = 0; k < vd->nfields; k++) {
                            uint32_t raw;
                            if (!dec_u32(&b, &raw, err)) {
                                goto fail;
                            }
                            vd->field_types[k] = (TypeId)raw;
                        }
                    }
                }
            }
        }
    }

    if (out->nglobals > 0) {
        size_t bytes = 0;
        const uint8_t *gdata = NULL;
        if (util_mul_overflow((size_t)out->nglobals, 16u, &bytes) ||
            !dec_bytes(&b, bytes, &gdata, err)) {
            if (*err == NULL) {
                *err = "global table size overflow";
            }
            goto fail;
        }
        out->globals = (BcGlobal *)calloc((size_t)out->nglobals,
                                          sizeof(BcGlobal));
        if (out->globals == NULL) {
            *err = "out of memory decoding globals";
            goto fail;
        }
        for (i = 0; i < out->nglobals; i++) {
            const uint8_t *rec = gdata + (size_t)i * 16u;
            uint32_t gty = get_u32(rec);
            uint32_t gflags = get_u32(rec + 4u);
            uint64_t gbits = get_u64(rec + 8u);
            TypeKind gk;
            if ((size_t)gty >= (size_t)out->ntypes) {
                *err = "global type out of range";
                goto fail;
            }
            gk = (TypeKind)out->types[gty].kind;
            if (gk == TY_VOID || gk == TY_THREAD || gk == TY_BUF ||
                (gflags & ~(BC_GLOBAL_ATOMIC | BC_GLOBAL_STATIC |
                            BC_GLOBAL_DROP | BC_GLOBAL_TLS)) != 0) {
                *err = "invalid global record";
                goto fail;
            }
            if ((gflags & BC_GLOBAL_TLS) != 0 &&
                ((gflags & BC_GLOBAL_STATIC) == 0 ||
                 (gflags & (BC_GLOBAL_ATOMIC | BC_GLOBAL_DROP)) != 0 ||
                 !(gk == TY_BOOL || typekind_is_integer(gk)))) {
                *err = "invalid global record";
                goto fail;
            }
            if (((gflags & BC_GLOBAL_ATOMIC) != 0 &&
                 !(gk == TY_BOOL || typekind_is_integer(gk) ||
                   typekind_is_float(gk))) ||
                ((gflags & BC_GLOBAL_STATIC) != 0 &&
                 !(gk == TY_BOOL || typekind_is_integer(gk))) ||
                ((gflags & BC_GLOBAL_STATIC) == 0 && gbits != 0) ||
                ((gflags & BC_GLOBAL_DROP) != 0 &&
                 gk != TY_STRUCT && gk != TY_ENUM && gk != TY_ARRAY &&
                 gk != TY_STR) ||
                (gk == TY_BOOL && gbits > 1u) ||
                ((gk == TY_I32 || gk == TY_U32) &&
                 gbits > UINT32_MAX)) {
                *err = "invalid global record";
                goto fail;
            }
            out->globals[i].type = (TypeId)gty;
            out->globals[i].flags = gflags;
            out->globals[i].init_bits = gbits;
        }
    }

    if (out->nfuncs > 0) {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)out->nfuncs, sizeof(BcFunction),
                              &bytes)) {
            *err = "function table size overflow";
            goto fail;
        }
        out->funcs = (BcFunction *)calloc(1, bytes);
        if (out->funcs == NULL) {
            *err = "out of memory decoding functions";
            goto fail;
        }
    }

    for (i = 0; i < out->nfuncs; i++) {
        BcFunction *fn = &out->funcs[i];
        uint32_t ret_raw;
        uint32_t j;
        size_t bytes = 0;
        const uint8_t *name_data = NULL;
        if (!dec_u32(&b, &fn->name_len, err)) {
            goto fail;
        }
        if (fn->name_len > 255u) {
            *err = "function name exceeds limit";
            goto fail;
        }
        if (fn->name_len > 0) {
            if (!dec_bytes(&b, (size_t)fn->name_len, &name_data, err)) {
                goto fail;
            }
            fn->name = (uint8_t *)malloc((size_t)fn->name_len);
            if (fn->name == NULL) {
                *err = "out of memory decoding function name";
                goto fail;
            }
            memcpy(fn->name, name_data, (size_t)fn->name_len);
        }
        if (!dec_u32(&b, &fn->nparams, err) ||
            !dec_u32(&b, &fn->local_count, err) ||
            !dec_u32(&b, &ret_raw, err) ||
            !dec_u32(&b, &fn->flags, err) ||
            !dec_u32(&b, &fn->code_len, err)) {
            goto fail;
        }
        fn->ret_type = (TypeId)ret_raw;
        if (fn->nparams > fn->local_count) {
            *err = "parameter count exceeds local count";
            goto fail;
        }
        if ((fn->flags & ~(BC_FUNC_EXTERN | BC_FUNC_EXPORT)) != 0) {
            *err = "invalid function flags";
            goto fail;
        }
        if ((fn->flags & BC_FUNC_EXTERN) != 0 && fn->code_len != 0) {
            *err = "extern function has code";
            goto fail;
        }
        if ((size_t)fn->local_count > (b.len - b.off) / 4u) {
            *err = "local type table exceeds input";
            goto fail;
        }
        if (fn->local_count > 0) {
            if (util_mul_overflow((size_t)fn->local_count, sizeof(TypeId),
                                  &bytes)) {
                *err = "local type table size overflow";
                goto fail;
            }
            fn->local_types = (TypeId *)malloc(bytes);
            if (fn->local_types == NULL) {
                *err = "out of memory decoding locals";
                goto fail;
            }
            for (j = 0; j < fn->local_count; j++) {
                uint32_t raw;
                if (!dec_u32(&b, &raw, err)) {
                    goto fail;
                }
                fn->local_types[j] = (TypeId)raw;
            }
        }
        {
            size_t code_bytes = 0;
            if ((size_t)fn->code_len >
                (b.len - b.off) / BC_INSTR_SIZE) {
                *err = "code length exceeds input";
                goto fail;
            }
            if (util_mul_overflow((size_t)fn->code_len, BC_INSTR_SIZE,
                                  &code_bytes)) {
                *err = "code size overflow";
                goto fail;
            }
            if (fn->code_len > 0) {
                if (util_mul_overflow((size_t)fn->code_len,
                                      sizeof(BcInstr), &bytes)) {
                    *err = "instruction array size overflow";
                    goto fail;
                }
                fn->code = (BcInstr *)calloc(1, bytes);
                if (fn->code == NULL) {
                    *err = "out of memory decoding code";
                    goto fail;
                }
            }
            for (j = 0; j < fn->code_len; j++) {
                const uint8_t *rec;
                if (!dec_bytes(&b, BC_INSTR_SIZE, &rec, err)) {
                    goto fail;
                }
                if (rec[1] != 0 || rec[2] != 0 || rec[3] != 0) {
                    *err = "nonzero instruction padding";
                    goto fail;
                }
                fn->code[j].op = rec[0];
                fn->code[j].operand = get_u32(rec + 4);
                fn->code[j].imm = get_u64(rec + 8);
                fn->code[j].line = get_u32(rec + 16);
                fn->code[j].col = get_u32(rec + 20);
            }
            (void)code_bytes;
        }
    }

    if (b.off != b.len) {
        *err = "trailing bytes after module";
        goto fail;
    }
    bc_module_index_types(out);
    return true;

fail:
    bc_module_destroy(out);
    return false;
}
