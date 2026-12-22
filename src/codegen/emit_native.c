#include "codegen/emit_native.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen/native_x64.h"
#include "common/util.h"
#include "ir/builtins.h"
#include "ir/layout.h"
#include "runtime/rt.h"
#include "sema/sema.h"

/* ------------------------------------------------------------------ */
/* Bytecode stack / type analysis (mirrors the C emitter's verifier-   */
/* backed abstract stack; keeps the same types at every instruction)   */
/* ------------------------------------------------------------------ */

typedef struct FnAnalysis {
    int32_t *depth;
    TypeId *types; /* [pc * max_depth + slot] */
    bool *reachable;
    bool *edge_target;
    uint32_t max_depth;
} FnAnalysis;

static void analysis_free(FnAnalysis *a) {
    free(a->depth);
    free(a->types);
    free(a->reachable);
    free(a->edge_target);
    memset(a, 0, sizeof(*a));
}

static bool binary_type(BcOp op, TypeId *ty, bool *is_cmp) {
    switch (op) {
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
    case BC_SHL_I32: case BC_SHR_I32:
        *ty = TID_I32; *is_cmp = false; return true;
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
    case BC_SHL_I64: case BC_SHR_I64:
        *ty = TID_I64; *is_cmp = false; return true;
    case BC_ADD_U32: case BC_SUB_U32: case BC_MUL_U32:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
    case BC_SHL_U32: case BC_SHR_U32:
        *ty = TID_U32; *is_cmp = false; return true;
    case BC_ADD_U64: case BC_SUB_U64: case BC_MUL_U64:
    case BC_DIV_U64: case BC_MOD_U64:
    case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64:
    case BC_SHL_U64: case BC_SHR_U64:
        *ty = TID_U64; *is_cmp = false; return true;
    case BC_EQ_I32: case BC_NE_I32: case BC_LT_I32: case BC_LE_I32:
    case BC_GT_I32: case BC_GE_I32:
        *ty = TID_I32; *is_cmp = true; return true;
    case BC_EQ_I64: case BC_NE_I64: case BC_LT_I64: case BC_LE_I64:
    case BC_GT_I64: case BC_GE_I64:
        *ty = TID_I64; *is_cmp = true; return true;
    case BC_EQ_U32: case BC_NE_U32: case BC_LT_U32: case BC_LE_U32:
    case BC_GT_U32: case BC_GE_U32:
        *ty = TID_U32; *is_cmp = true; return true;
    case BC_EQ_U64: case BC_NE_U64: case BC_LT_U64: case BC_LE_U64:
    case BC_GT_U64: case BC_GE_U64:
        *ty = TID_U64; *is_cmp = true; return true;
    case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
        *ty = TID_F32; *is_cmp = false; return true;
    case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
        *ty = TID_F64; *is_cmp = false; return true;
    case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
    case BC_GT_F32: case BC_GE_F32:
        *ty = TID_F32; *is_cmp = true; return true;
    case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
    case BC_GT_F64: case BC_GE_F64:
        *ty = TID_F64; *is_cmp = true; return true;
    default:
        return false;
    }
}

static bool ins_effect(const BcModule *mod, const BcInstr *ins,
                       int32_t *out_net, bool *out_terminal,
                       bool *out_jump, bool *out_cond,
                       uint32_t *out_target) {
    BcOp op = (BcOp)ins->op;
    int32_t net = 0;
    *out_terminal = false;
    *out_jump = false;
    *out_cond = false;
    *out_target = 0;
    if (op == BC_NOP) {
        net = 0;
    } else if ((op >= BC_PUSH_I32 && op <= BC_PUSH_STR) ||
               op == BC_PUSH_F32 || op == BC_PUSH_F64) {
        net = 1;
    } else if (op == BC_LOAD || op == BC_GLOBAL_LOAD ||
               op == BC_MAKE_GLOBAL_REF) {
        net = 1;
    } else if (op == BC_STORE || op == BC_POP || op == BC_GLOBAL_STORE) {
        net = -1;
    } else if (op == BC_NEG_I32 || op == BC_NEG_I64 ||
               op == BC_NEG_F32 || op == BC_NEG_F64 || op == BC_NOT_BOOL ||
               op == BC_BITNOT_I32 || op == BC_BITNOT_I64 ||
               op == BC_BITNOT_U32 || op == BC_BITNOT_U64) {
        net = 0;
    } else if (op == BC_EQ_BOOL || op == BC_NE_BOOL ||
               op == BC_EQ_STR || op == BC_NE_STR ||
               op == BC_LT_STR || op == BC_LE_STR ||
               op == BC_GT_STR || op == BC_GE_STR) {
        net = -1;
    } else if (op == BC_STR_FROM) {
        net = 0;
    } else if (op == BC_ARRAY_NEW) {
        net = 1 - (int32_t)mod->types[ins->operand].array_len;
    } else if (op == BC_MAKE_SLICE || op == BC_PTR_NULL ||
               op == BC_PUSH_FN) {
        net = 1;
    } else if (op == BC_CALL_INDIRECT) {
        const BcTypeDef *td = &mod->types[ins->operand];
        net = -(int32_t)(td->nfields + 1u) +
              (td->base == TID_VOID ? 0 : 1);
    } else if (op == BC_MAKE_CLOSURE) {
        net = 1 - (int32_t)BC_CLOSURE_IMM_NCAP(ins->imm);
    } else if (op == BC_CALL_FN) {
        const BcTypeDef *ftd = &mod->types[ins->operand];
        net = -((int32_t)ftd->nfields + 1) +
              (ftd->base == (TypeId)TID_VOID ? 0 : 1);
    } else if (op == BC_SLICE_NEW) {
        net = 1 - (int32_t)ins->imm;
    } else if (op == BC_SLICE_RANGE) {
        net = -2;
    } else if (op == BC_SLICE_SET) {
        net = -3;
    } else if (op == BC_SLICE_LEN) {
        net = 0;
    } else if (op == BC_ARRAY_GET || op == BC_ARRAY_GET_NC ||
               op == BC_STR_GET || op == BC_SLICE_GET ||
               op == BC_PTR_ADD || op == BC_PTR_SUB) {
        net = -1;
    } else if (op == BC_ARRAY_SET_LOCAL || op == BC_ARRAY_SET_LOCAL_NC) {
        net = -2;
    } else if (op == BC_SLOT_LOAD) {
        net = -1;
    } else if (op == BC_SLOT_STORE) {
        net = -3;
    } else if (op == BC_SLOT_GET_OPT) {
        net = -2;
    } else if (op == BC_SLOT_TRY_PUSH) {
        net = -3;
    } else {
        TypeId bt;
        bool is_cmp;
        if (binary_type(op, &bt, &is_cmp)) {
            (void)bt;
            (void)is_cmp;
            net = -1;
        } else if (op == BC_JMP) {
            *out_jump = true;
            *out_target = ins->operand;
            net = 0;
        } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
            *out_jump = true;
            *out_cond = true;
            *out_target = ins->operand;
            net = -1;
        } else if (op == BC_CALL) {
            const BcFunction *callee = &mod->funcs[ins->operand];
            net = -(int32_t)callee->nparams +
                  (callee->ret_type == TID_VOID ? 0 : 1);
        } else if (op == BC_CALL_BUILTIN) {
            uint32_t np = 0;
            TypeId rty = TID_VOID;
            if (!bc_builtin_shape(mod, ins->operand, ins->imm, &np, &rty)) {
                return false;
            }
            net = -(int32_t)np + (rty == TID_VOID ? 0 : 1);
        } else if (op == BC_STRUCT_NEW) {
            const BcTypeDef *td = &mod->types[ins->operand];
            net = 1 - (int32_t)td->nfields;
        } else if (op == BC_ENUM_NEW) {
            net = 1 - (int32_t)(ins->imm >> 32);
        } else if (op == BC_FIELD_GET || op == BC_ENUM_TAG ||
                   op == BC_ENUM_PAYLOAD || op == BC_DEREF_LOAD ||
                   op == BC_CAST) {
            net = 0;
        } else if (op == BC_FIELD_SET || op == BC_DEREF_STORE ||
                   op == BC_FIELD_SET_REF) {
            net = -2;
        } else if (op == BC_FIELD_SET_LOCAL) {
            net = -1;
        } else if (op == BC_CONTRACT_CHECK) {
            net = -1;
        } else if (op == BC_MAKE_REF) {
            net = 1;
        } else if (op == BC_SPAWN) {
            net = 1 - (int32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
        } else if (op == BC_SCOPE_ENTER || op == BC_SCOPE_EXIT ||
                   op == BC_SCOPE_TRACK || op == BC_SELECT_BEGIN) {
            net = 0;
        } else if (op == BC_SELECT_ARM) {
            if (ins->operand <= 1u) net = -2;
            else if (ins->operand == 2u) net = -1;
            else if (ins->operand == 3u) net = 0;
            else return false;
        } else if (op == BC_SELECT_RUN) {
            net = 1;
        } else if (op == BC_RETURN_VALUE) {
            net = -1;
            *out_terminal = true;
        } else if (op == BC_RETURN_VOID || op == BC_TRAP_INTERNAL) {
            net = 0;
            *out_terminal = true;
        } else if (op == BC_THROW) {
            net = -1;
        } else if (op == BC_EXC_CHECK) {
            *out_jump = true;
            *out_cond = true;
            *out_target = ins->operand;
            net = 0;
        } else if (op == BC_EXC_TAKE) {
            net = 0;
        } else if (op == BC_ZERO) {
            net = 1;
        } else {
            return false;
        }
    }
    *out_net = net;
    return true;
}

static bool find_ref_type(const BcModule *mod, TypeId base, bool is_mut,
                          TypeId *out) {
    uint32_t i;
    uint32_t want = is_mut ? (uint32_t)TY_REF_MUT : (uint32_t)TY_REF_SHARED;
    for (i = 0; i < mod->ntypes; i++) {
        if (mod->types[i].kind == want && mod->types[i].base == base) {
            *out = (TypeId)i;
            return true;
        }
    }
    return false;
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

static bool analyze_function(const BcModule *mod, const BcFunction *fn,
                             FnAnalysis *out, const char **err) {
    uint32_t pc;
    uint32_t *queue = NULL;
    uint32_t qhead = 0;
    uint32_t qtail = 0;
    memset(out, 0, sizeof(*out));
    if (fn->code_len == 0 || fn->code == NULL) {
        *err = "function has no code";
        return false;
    }
    out->depth = (int32_t *)malloc((size_t)fn->code_len * sizeof(int32_t));
    out->reachable = (bool *)calloc((size_t)fn->code_len, sizeof(bool));
    out->edge_target = (bool *)calloc((size_t)fn->code_len, sizeof(bool));
    queue = (uint32_t *)malloc((size_t)fn->code_len * sizeof(uint32_t));
    if (out->depth == NULL || out->reachable == NULL ||
        out->edge_target == NULL || queue == NULL) {
        free(queue);
        analysis_free(out);
        *err = "out of memory analyzing native function";
        return false;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        out->depth[pc] = -1;
    }
    out->depth[0] = 0;
    out->reachable[0] = true;
    queue[qtail++] = 0;
    out->max_depth = 0;
    while (qhead < qtail) {
        uint32_t cur = queue[qhead++];
        int32_t net = 0;
        int32_t after;
        bool terminal = false;
        bool jump = false;
        bool cond = false;
        uint32_t target = 0;
        if (!ins_effect(mod, &fn->code[cur], &net, &terminal, &jump, &cond,
                        &target)) {
            free(queue);
            analysis_free(out);
            *err = "unknown opcode during native analysis";
            return false;
        }
        after = out->depth[cur] + net;
        if (after < 0) {
            free(queue);
            analysis_free(out);
            *err = "negative stack depth during native analysis";
            return false;
        }
        if ((uint32_t)after > out->max_depth) {
            out->max_depth = (uint32_t)after;
        }
        if (jump) {
            if (target >= fn->code_len) {
                free(queue);
                analysis_free(out);
                *err = "jump target out of range during native analysis";
                return false;
            }
            out->edge_target[target] = true;
            if (!out->reachable[target]) {
                out->reachable[target] = true;
                out->depth[target] =
                    (BcOp)fn->code[cur].op == BC_EXC_CHECK ? 0 : after;
                queue[qtail++] = target;
            }
        }
        if (!terminal && !jump) {
            if (cur + 1u >= fn->code_len) {
                free(queue);
                analysis_free(out);
                *err = "fallthrough past end during native analysis";
                return false;
            }
            if (!out->reachable[cur + 1u]) {
                out->reachable[cur + 1u] = true;
                out->depth[cur + 1u] = after;
                queue[qtail++] = cur + 1u;
            }
        } else if (!terminal && cond) {
            if (cur + 1u >= fn->code_len) {
                free(queue);
                analysis_free(out);
                *err = "fallthrough past end during native analysis";
                return false;
            }
            if (!out->reachable[cur + 1u]) {
                out->reachable[cur + 1u] = true;
                out->depth[cur + 1u] = after;
                queue[qtail++] = cur + 1u;
            }
        }
    }
    free(queue);
    queue = NULL;
    {
        uint32_t md = out->max_depth == 0 ? 1u : out->max_depth;
        size_t type_bytes = 0;
        uint32_t i;
        if (util_mul_overflow((size_t)fn->code_len, (size_t)md, &type_bytes) ||
            util_mul_overflow(type_bytes, sizeof(TypeId), &type_bytes)) {
            analysis_free(out);
            *err = "native type analysis overflow";
            return false;
        }
        out->types = (TypeId *)calloc(1u, type_bytes);
        if (out->types == NULL) {
            analysis_free(out);
            *err = "out of memory analyzing native stack types";
            return false;
        }
        out->max_depth = md;
        for (i = 0; i < fn->code_len; i++) {
            if (out->reachable[i]) {
                out->depth[i] = -1;
            }
        }
    }
    {
        uint32_t md = out->max_depth;
        TypeId *scratch = (TypeId *)malloc((size_t)md * sizeof(TypeId));
        uint32_t *queue2 =
            (uint32_t *)malloc((size_t)fn->code_len * sizeof(uint32_t));
        uint32_t h = 0;
        uint32_t t = 0;
        if (scratch == NULL || queue2 == NULL) {
            free(scratch);
            free(queue2);
            analysis_free(out);
            *err = "out of memory during native typed analysis";
            return false;
        }
        out->depth[0] = 0;
        queue2[t++] = 0;
        while (h < t) {
            uint32_t cur = queue2[h++];
            int32_t d = out->depth[cur];
            BcInstr ins = fn->code[cur];
            BcOp op = (BcOp)ins.op;
            int32_t nd = d;
            bool terminal = false;
            bool jump = false;
            bool cond = false;
            bool reset_target = false;
            uint32_t target = 0;
            if (d > 0) {
                memcpy(scratch, &out->types[(size_t)cur * md],
                       (size_t)d * sizeof(TypeId));
            }
#define NF(x) do { free(scratch); free(queue2); analysis_free(out); \
                   *err = (x); return false; } while (0)
            if (op == BC_NOP) {
                /* nothing */
            } else if (op == BC_PUSH_I32) { scratch[nd++] = TID_I32;
            } else if (op == BC_PUSH_I64) { scratch[nd++] = TID_I64;
            } else if (op == BC_PUSH_U32) { scratch[nd++] = TID_U32;
            } else if (op == BC_PUSH_U64) { scratch[nd++] = TID_U64;
            } else if (op == BC_PUSH_F32) { scratch[nd++] = TID_F32;
            } else if (op == BC_PUSH_F64) { scratch[nd++] = TID_F64;
            } else if (op == BC_PUSH_BOOL) { scratch[nd++] = TID_BOOL;
            } else if (op == BC_PUSH_STR) { scratch[nd++] = TID_STR;
            } else if (op == BC_LOAD) {
                scratch[nd++] = fn->local_types[ins.operand];
            } else if (op == BC_STORE || op == BC_POP) {
                if (nd <= 0) { NF("type stack underflow"); }
                nd--;
            } else if (op == BC_GLOBAL_LOAD) {
                if (ins.operand >= mod->nglobals) { NF("invalid global load"); }
                scratch[nd++] = mod->globals[ins.operand].type;
            } else if (op == BC_GLOBAL_STORE) {
                if (ins.operand >= mod->nglobals || nd <= 0) {
                    NF("invalid global store");
                }
                nd--;
            } else if (op == BC_NEG_I32) { scratch[nd - 1] = TID_I32;
            } else if (op == BC_NEG_I64) { scratch[nd - 1] = TID_I64;
            } else if (op == BC_NEG_F32) { scratch[nd - 1] = TID_F32;
            } else if (op == BC_NEG_F64) { scratch[nd - 1] = TID_F64;
            } else if (op == BC_BITNOT_I32) { scratch[nd - 1] = TID_I32;
            } else if (op == BC_BITNOT_I64) { scratch[nd - 1] = TID_I64;
            } else if (op == BC_BITNOT_U32) { scratch[nd - 1] = TID_U32;
            } else if (op == BC_BITNOT_U64) { scratch[nd - 1] = TID_U64;
            } else if (op == BC_NOT_BOOL) { scratch[nd - 1] = TID_BOOL;
            } else if (op == BC_EQ_BOOL || op == BC_NE_BOOL) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2; scratch[nd++] = TID_BOOL;
            } else if (op == BC_EQ_STR || op == BC_NE_STR ||
                       op == BC_LT_STR || op == BC_LE_STR ||
                       op == BC_GT_STR || op == BC_GE_STR) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2; scratch[nd++] = TID_BOOL;
            } else if (op == BC_STR_GET) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2; scratch[nd++] = TID_I32;
            } else if (op == BC_STR_FROM) {
                if (nd < 1) { NF("type stack underflow"); }
                scratch[nd - 1] = TID_STR;
            } else if (op == BC_ARRAY_NEW) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < (int32_t)td->array_len) { NF("type stack underflow"); }
                nd -= (int32_t)td->array_len;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_ARRAY_GET || op == BC_ARRAY_GET_NC) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
                scratch[nd++] = td->base;
            } else if (op == BC_ARRAY_SET_LOCAL ||
                       op == BC_ARRAY_SET_LOCAL_NC) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
            } else if (op == BC_SLOT_LOAD) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_SLOT_STORE) {
                if (nd < 3) { NF("type stack underflow"); }
                nd -= 3;
            } else if (op == BC_SLOT_GET_OPT) {
                if (nd < 3) { NF("type stack underflow"); }
                nd -= 3;
                scratch[nd++] = (TypeId)ins.imm;
            } else if (op == BC_SLOT_TRY_PUSH) {
                if (nd < 4) { NF("type stack underflow"); }
                nd -= 4;
                scratch[nd++] = TID_I64;
            } else if (op == BC_MAKE_SLICE || op == BC_PTR_NULL) {
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_SLICE_NEW) {
                uint32_t k;
                if (nd < (int32_t)ins.imm) { NF("type stack underflow"); }
                for (k = 0; k < (uint32_t)ins.imm; k++) {
                    scratch[nd - 1 - (int32_t)k] = mod->types[ins.operand].base;
                }
                nd -= (int32_t)ins.imm;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_SLICE_GET) {
                TypeId st;
                if (nd < 2) { NF("type stack underflow"); }
                st = scratch[nd - 2];
                if ((size_t)st >= mod->ntypes || !is_slice_kind(mod, st)) {
                    NF("invalid slice get type");
                }
                nd -= 2;
                scratch[nd++] = mod->types[st].base;
            } else if (op == BC_SLICE_SET) {
                if (nd < 3) { NF("type stack underflow"); }
                nd -= 3;
            } else if (op == BC_SLICE_RANGE) {
                TypeId st;
                if (nd < 3) { NF("type stack underflow"); }
                st = scratch[nd - 3];
                if ((size_t)st >= mod->ntypes || !is_slice_kind(mod, st)) {
                    NF("invalid slice range type");
                }
                nd -= 3;
                scratch[nd++] = st;
            } else if (op == BC_SLICE_LEN) {
                if (nd < 1) { NF("type stack underflow"); }
                scratch[nd - 1] = TID_I64;
            } else if (op == BC_PUSH_FN) {
                if (nd >= (int32_t)md) { NF("type stack overflow"); }
                scratch[nd++] = (TypeId)ins.imm;
            } else if (op == BC_CALL_INDIRECT) {
                const BcTypeDef *ftd;
                if (ins.operand >= mod->ntypes) {
                    NF("invalid indirect call type");
                }
                ftd = &mod->types[ins.operand];
                if (ftd->kind != (uint32_t)TY_FN_PTR ||
                    nd < (int32_t)(ftd->nfields + 1u)) {
                    NF("type stack underflow");
                }
                nd -= (int32_t)(ftd->nfields + 1u);
                if (ftd->base != (TypeId)TID_VOID) {
                    scratch[nd++] = ftd->base;
                }
            } else if (op == BC_MAKE_CLOSURE) {
                uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins.imm);
                TypeId ft = BC_CLOSURE_IMM_TYPE(ins.imm);
                if (ft >= mod->ntypes ||
                    mod->types[ft].kind != (uint32_t)TY_FN) {
                    NF("invalid closure type");
                }
                if (nd < (int32_t)ncap) { NF("type stack underflow"); }
                nd -= (int32_t)ncap;
                scratch[nd++] = ft;
            } else if (op == BC_CALL_FN) {
                const BcTypeDef *ftd;
                if (ins.operand >= mod->ntypes) {
                    NF("invalid function call type");
                }
                ftd = &mod->types[ins.operand];
                if (ftd->kind != (uint32_t)TY_FN) {
                    NF("invalid function call type");
                }
                if (nd < (int32_t)(ftd->nfields + 1u)) {
                    NF("type stack underflow");
                }
                nd -= (int32_t)(ftd->nfields + 1u);
                if (ftd->base != (TypeId)TID_VOID) {
                    scratch[nd++] = ftd->base;
                }
            } else if (op == BC_PTR_ADD || op == BC_PTR_SUB) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (binary_type(op, &(TypeId){0}, &(bool){false})) {
                TypeId bt;
                bool is_cmp;
                (void)binary_type(op, &bt, &is_cmp);
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
                scratch[nd++] = is_cmp ? TID_BOOL : bt;
            } else if (op == BC_JMP) {
                jump = true;
                target = ins.operand;
            } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
                if (nd < 1) { NF("type stack underflow"); }
                nd--;
                jump = true;
                cond = true;
                target = ins.operand;
            } else if (op == BC_CALL) {
                const BcFunction *callee = &mod->funcs[ins.operand];
                if (nd < (int32_t)callee->nparams) { NF("type stack underflow"); }
                nd -= (int32_t)callee->nparams;
                if (callee->ret_type != TID_VOID) {
                    scratch[nd++] = callee->ret_type;
                }
            } else if (op == BC_CALL_BUILTIN) {
                uint32_t np = 0;
                TypeId rty = TID_VOID;
                if (!bc_builtin_shape(mod, ins.operand, ins.imm, &np, &rty) ||
                    nd < (int32_t)np) {
                    NF("invalid builtin shape");
                }
                nd -= (int32_t)np;
                if (rty != TID_VOID) {
                    scratch[nd++] = rty;
                }
            } else if (op == BC_STRUCT_NEW) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < (int32_t)td->nfields) { NF("type stack underflow"); }
                nd -= (int32_t)td->nfields;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_ENUM_NEW) {
                uint32_t nargs = (uint32_t)(ins.imm >> 32);
                if (nd < (int32_t)nargs) { NF("type stack underflow"); }
                nd -= (int32_t)nargs;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_FIELD_GET) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < 1 || ins.imm >= td->nfields) {
                    NF("type stack underflow");
                }
                scratch[nd - 1] = td->field_types[ins.imm];
            } else if (op == BC_FIELD_SET) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
            } else if (op == BC_FIELD_SET_LOCAL) {
                if (nd < 1) { NF("type stack underflow"); }
                nd -= 1;
            } else if (op == BC_FIELD_SET_REF) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
            } else if (op == BC_ENUM_TAG) {
                if (nd < 1) { NF("type stack underflow"); }
                scratch[nd - 1] = TID_U32;
            } else if (op == BC_ENUM_PAYLOAD) {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
                uint32_t field = (uint32_t)(ins.imm >> 32);
                if (nd < 1 || variant >= td->nvariants ||
                    field >= td->variants[variant].nfields) {
                    NF("invalid enum payload type");
                }
                scratch[nd - 1] = td->variants[variant].field_types[field];
            } else if (op == BC_MAKE_REF) {
                TypeId ref_ty;
                if (ins.operand >= fn->local_count ||
                    !find_ref_type(mod, fn->local_types[ins.operand],
                                   ins.imm != 0, &ref_ty)) {
                    NF("missing reference type");
                }
                scratch[nd++] = ref_ty;
            } else if (op == BC_MAKE_GLOBAL_REF) {
                TypeId ref_ty;
                if (ins.operand >= mod->nglobals ||
                    !find_ref_type(mod, mod->globals[ins.operand].type,
                                   ins.imm != 0, &ref_ty)) {
                    NF("missing global reference type");
                }
                scratch[nd++] = ref_ty;
            } else if (op == BC_DEREF_LOAD) {
                TypeId ref_ty;
                if (nd < 1) { NF("type stack underflow"); }
                ref_ty = scratch[nd - 1];
                if ((size_t)ref_ty >= mod->ntypes ||
                    (!is_ref_kind(mod, ref_ty) && !is_ptr_kind(mod, ref_ty))) {
                    NF("deref non-reference");
                }
                scratch[nd - 1] = mod->types[ref_ty].base;
            } else if (op == BC_DEREF_STORE) {
                if (nd < 2) { NF("type stack underflow"); }
                nd -= 2;
            } else if (op == BC_CAST) {
                if (nd < 1) { NF("type stack underflow"); }
                scratch[nd - 1] = (TypeId)ins.operand;
            } else if (op == BC_SPAWN) {
                uint32_t nargs = (uint32_t)(ins.imm & BC_SPAWN_NARGS_MASK);
                if (nd < (int32_t)nargs) { NF("type stack underflow"); }
                nd -= (int32_t)nargs;
                scratch[nd++] = TID_THREAD;
            } else if (op == BC_SCOPE_ENTER || op == BC_SCOPE_EXIT ||
                       op == BC_SCOPE_TRACK || op == BC_SELECT_BEGIN) {
                /* nothing */
            } else if (op == BC_SELECT_ARM) {
                int32_t pops = ins.operand <= 1u ? 2 :
                               (ins.operand == 2u ? 1 : 0);
                if (ins.operand > 3u || nd < pops) {
                    NF("type stack underflow");
                }
                nd -= pops;
            } else if (op == BC_SELECT_RUN) {
                scratch[nd++] = TID_I64;
            } else if (op == BC_CONTRACT_CHECK) {
                if (nd < 1) { NF("type stack underflow"); }
                nd--;
            } else if (op == BC_RETURN_VALUE) {
                if (nd < 1) { NF("type stack underflow"); }
                nd--;
                terminal = true;
            } else if (op == BC_RETURN_VOID || op == BC_TRAP_INTERNAL) {
                terminal = true;
            } else if (op == BC_THROW) {
                if (nd < 1) { NF("type stack underflow"); }
                if (scratch[nd - 1] != (TypeId)ins.operand) {
                    NF("throw operand type mismatch");
                }
                nd--;
            } else if (op == BC_EXC_CHECK) {
                jump = true;
                cond = true;
                reset_target = true;
                target = ins.operand;
            } else if (op == BC_EXC_TAKE) {
                /* no operand stack effect */
            } else if (op == BC_ZERO) {
                scratch[nd++] = (TypeId)ins.operand;
            } else {
                NF("unknown opcode during native typed analysis");
            }
            if (op == BC_JMP) {
                jump = true;
                target = ins.operand;
            } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
                jump = true;
                cond = true;
                target = ins.operand;
            }
            if (jump) {
                if (target >= fn->code_len) { NF("jump target out of range"); }
                if (reset_target) {
                    if (out->depth[target] < 0) {
                        out->depth[target] = 0;
                        queue2[t++] = target;
                    } else if (out->depth[target] != 0) {
                        NF("inconsistent exception handler depth");
                    }
                } else if (out->depth[target] < 0) {
                    out->depth[target] = nd;
                    if (nd > 0) {
                        memcpy(&out->types[(size_t)target * md], scratch,
                               (size_t)nd * sizeof(TypeId));
                    }
                    queue2[t++] = target;
                }
            }
            if (!terminal && ((!jump) || cond)) {
                uint32_t fall = cur + 1u;
                if (fall >= fn->code_len) {
                    NF("fallthrough past end during native analysis");
                }
                if (out->depth[fall] < 0) {
                    out->depth[fall] = nd;
                    if (nd > 0) {
                        memcpy(&out->types[(size_t)fall * md], scratch,
                               (size_t)nd * sizeof(TypeId));
                    }
                    queue2[t++] = fall;
                }
            }
#undef NF
        }
        free(scratch);
        free(queue2);
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        out->reachable[pc] = out->depth[pc] >= 0;
    }
    return true;
}

static TypeId stack_type_before(const FnAnalysis *a, uint32_t pc,
                                uint32_t depth, int32_t idx) {
    if (idx < 0 || (uint32_t)idx >= depth) {
        return TID_INVALID;
    }
    return a->types[(size_t)pc * a->max_depth + (uint32_t)idx];
}

/* ------------------------------------------------------------------ */
/* Extraction of the local helpers shared by the native emitter         */
/* ------------------------------------------------------------------ */

static bool is_aggregate_kind(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return false;
    }
    return mod->types[id].kind == (uint32_t)TY_STRUCT ||
           mod->types[id].kind == (uint32_t)TY_ENUM ||
           mod->types[id].kind == (uint32_t)TY_ARRAY;
}

static uint32_t align_up_u32(uint32_t v, uint32_t a) {
    if (a <= 1u) {
        return v;
    }
    return (v + a - 1u) / a * a;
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

/* ------------------------------------------------------------------ */
/* SysV AMD64 type classification                                       */
/* ------------------------------------------------------------------ */

typedef enum AClass {
    AC_NONE = 0,
    AC_INT = 1,
    AC_SSE = 2
} AClass;

typedef struct TypeSig {
    bool memory;
    uint32_t size;
    uint32_t align;
    int nclass;
    AClass cls[2];
} TypeSig;

static void merge_class(AClass *slot, AClass c) {
    if (*slot == AC_NONE) {
        *slot = c;
    } else if (*slot == AC_SSE && c == AC_INT) {
        *slot = AC_INT;
    } else if (*slot == AC_INT) {
        *slot = AC_INT;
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
                               TypeSig *sig);

static bool classify_leaf(const BcModule *mod, TypeId id, uint32_t off,
                          TypeSig *sig) {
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
            merge_class(&sig->cls[idx], AC_INT);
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
        merge_class(&sig->cls[i0], AC_INT);
        merge_class(&sig->cls[i1], AC_INT);
        return true;
    }
    if (td->kind == (uint32_t)TY_FN) {
        uint32_t i0 = off / 8u;
        uint32_t i1 = (off + 8u) / 8u;
        if (i0 >= 2u || i1 >= 2u) {
            sig->memory = true;
            return true;
        }
        merge_class(&sig->cls[i0], AC_INT);
        merge_class(&sig->cls[i1], AC_INT);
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
        merge_class(&sig->cls[i0], AC_INT);
        merge_class(&sig->cls[i1], AC_INT);
        return true;
    }
    {
        AClass c = (td->kind == (uint32_t)TY_F32 ||
                    td->kind == (uint32_t)TY_F64) ? AC_SSE : AC_INT;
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
                               TypeSig *sig) {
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
        merge_class(&sig->cls[tag_idx], AC_INT);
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

static bool type_sig(const BcModule *mod, TypeId id, TypeSig *out) {
    TypeLayout tl;
    memset(out, 0, sizeof(*out));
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
            out->cls[0] = AC_INT;
            return true;
        }
        if (tl.size > 16u) {
            out->memory = true;
            out->nclass = 0;
            return true;
        }
        out->nclass = (int)((tl.size + 7u) / 8u);
        if (!classify_aggregate(mod, id, 0, out)) {
            return false;
        }
        {
            int k;
            for (k = 0; k < out->nclass; k++) {
                if (out->cls[k] == AC_NONE) {
                    out->cls[k] = AC_INT;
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
            out->cls[0] = AC_SSE;
        } else if (k == TY_STR || k == TY_SLICE_SHARED ||
                   k == TY_SLICE_MUT) {
            out->cls[0] = AC_INT;
            out->cls[1] = AC_INT;
        } else {
            out->cls[0] = AC_INT;
            if (out->nclass == 2) {
                out->cls[1] = AC_INT;
            }
        }
    }
    return true;
}

static uint32_t sig_stack_size(const TypeSig *sig) {
    if (sig->size == 0) {
        return 0;
    }
    return align_up_u32(sig->size, 8u);
}

static uint32_t sig_chunk_size(const TypeSig *sig, int idx) {
    uint32_t rem;
    if ((uint32_t)idx * 8u >= sig->size) {
        return 0;
    }
    rem = sig->size - (uint32_t)idx * 8u;
    return rem < 8u ? rem : 8u;
}

/* ------------------------------------------------------------------ */
/* Module / function context                                            */
/* ------------------------------------------------------------------ */

typedef struct NCtx {
    X64Asm a;
    const BcModule *mod;
    const NativeEmitOptions *opts;
    const char *err;
    bool failed;
    bool trap_frames;
    bool track_frames;
    uint32_t *func_labels;
    uint32_t *func_syms;
    XSymBind *func_binds;
    uint32_t *tramp_labels;
    bool *tramp_used;
    uint32_t *closure_labels;
    bool *closure_used;
    uint32_t *closure_ncap;
    uint32_t *closure_ftype;
    uint32_t *str_syms;
    uint32_t *global_syms;
    uint32_t *funcname_syms;
    uint32_t srcpath_sym;
    uint32_t nl_sym;
    uint32_t dso_sym;
    uint32_t main_sym;
    uint32_t main_label;
    int opt_dummy;
} NCtx;

#define TMP_REGION_SIZE 64u
#define TMP_QWORD0 0u
#define TMP_QWORD1 8u
#define TMP_QWORD2 16u
#define TMP_QWORD3 24u
#define TMP_STR_PTR 32u
#define TMP_STR_LEN 40u

typedef struct FnCode {
    NCtx *c;
    const BcFunction *fn;
    uint32_t fn_index;
    FnAnalysis an;
    uint32_t *local_disp; /* [local_count] */
    uint32_t *stack_disp; /* [an.max_depth] */
    uint32_t *stack_size;
    uint32_t *pc_labels;
    uint32_t tmp_disp;
    uint32_t sret_ptr_disp;
    uint32_t sret_temp_disp; /* 32-byte RtException temp */
    uint32_t cl_args_disp;   /* pointer array for BC_CALL_FN */
    uint32_t cl_args_max;
    uint32_t cl_ret_disp;    /* closure return temp */
    uint32_t cl_ret_size;
    uint32_t cl_ret_align;
    uint32_t used_before_out;
    uint32_t frame_size;
    uint32_t out_area;
    bool has_sret;
    TypeSig ret_sig;
} FnCode;

static void nc_set_err(NCtx *c, const char *msg) {
    if (c->err == NULL) {
        c->err = msg;
    }
    c->failed = true;
}

static int32_t mem_disp(uint32_t disp, int32_t off) {
    int64_t v = -(int64_t)disp + (int64_t)off;
    return (int32_t)v;
}

static uint32_t rt_sym(NCtx *c, const char *name) {
    return x64_undef_sym(&c->a, name);
}

static uint32_t pc_label(FnCode *fc, uint32_t pc) {
    if ((size_t)pc >= fc->fn->code_len) {
        nc_set_err(fc->c, "invalid native branch target");
        return 0;
    }
    if (fc->pc_labels[pc] == UINT32_MAX) {
        fc->pc_labels[pc] = x64_new_label(&fc->c->a);
    }
    return fc->pc_labels[pc];
}

static uint32_t get_tramp_label(NCtx *c, uint32_t target) {
    if (c->tramp_labels[target] == UINT32_MAX) {
        c->tramp_labels[target] = x64_new_label(&c->a);
        c->tramp_used[target] = true;
    }
    return c->tramp_labels[target];
}

static void emit_trap(NCtx *c, uint32_t trap) {
    x64_mov_ri32(&c->a, XRDI, trap);
    x64_call_sym(&c->a, rt_sym(c, "rt_trap"));
}

/* Copy fixed bytes between [dst_base+dst_disp] and [src_base+src_disp].
 * Scratch clobbers RAX (and RDI/RSI/RCX for non-power sizes); base registers
 * must be RBP/R10/R11/RSP (never RAX/RDI/RSI/RCX). */
static void emit_copy_fixed(NCtx *c, XReg dst_base, int32_t dst_disp,
                            XReg src_base, int32_t src_disp, uint32_t size) {
    X64Asm *a = &c->a;
    if (size == 0) {
        return;
    }
    if (size == 1u) {
        x64_movzx_r32_m8(a, XRAX, src_base, src_disp);
        x64_mov_m8_r8(a, dst_base, dst_disp, XRAX);
        return;
    }
    if (size == 4u) {
        x64_mov_rm(a, false, XRAX, src_base, src_disp);
        x64_mov_mr(a, false, dst_base, dst_disp, XRAX);
        return;
    }
    if (size == 8u) {
        x64_mov_rm(a, true, XRAX, src_base, src_disp);
        x64_mov_mr(a, true, dst_base, dst_disp, XRAX);
        return;
    }
    if (size == 16u) {
        x64_mov_rm(a, true, XRAX, src_base, src_disp);
        x64_mov_rm(a, true, XRDX, src_base, src_disp + 8);
        x64_mov_mr(a, true, dst_base, dst_disp, XRAX);
        x64_mov_mr(a, true, dst_base, dst_disp + 8, XRDX);
        return;
    }
    x64_lea(a, XRDI, dst_base, dst_disp);
    x64_lea(a, XRSI, src_base, src_disp);
    x64_mov_ri32(a, XRCX, size);
    x64_cld(a);
    x64_rep_movsb(a);
}

static void emit_zero_mem(NCtx *c, XReg base, int32_t disp, uint32_t size) {
    X64Asm *a = &c->a;
    if (size == 0) {
        return;
    }
    if (size == 1u) {
        x64_mov_m8_ri8(a, base, disp, 0);
        return;
    }
    if (size == 4u) {
        x64_mov_m32_ri32(a, base, disp, 0);
        return;
    }
    if (size == 8u) {
        x64_mov_m64_ri32(a, base, disp, 0);
        return;
    }
    if (size == 16u) {
        x64_mov_m64_ri32(a, base, disp, 0);
        x64_mov_m64_ri32(a, base, disp + 8, 0);
        return;
    }
    x64_lea(a, XRDI, base, disp);
    x64_mov_ri32(a, XRCX, size);
    x64_alu_rr(a, 0x31u, false, XRAX, XRAX);
    x64_cld(a);
    x64_rep_stosb(a);
}

/* ------------------------------------------------------------------ */
/* Call argument/lowering helpers                                      */
/* ------------------------------------------------------------------ */

typedef enum CVKind {
    CV_MEM = 0,
    CV_IMM,
    CV_ADDR,
    CV_SYM
} CVKind;

typedef struct CallVal {
    CVKind kind;
    TypeId ty;
    int32_t disp;
    int32_t off;
    uint64_t imm;
    uint32_t sym;
} CallVal;

typedef struct ResolvedArg {
    CallVal v;
    TypeSig sig;
    bool is_stack;
    uint32_t stack_off;
    uint8_t cls[2];
    uint8_t regs[2]; /* GPR index or XMM index by class */
} ResolvedArg;

static CallVal cv_mem(int32_t disp, int32_t off, TypeId ty) {
    CallVal v;
    memset(&v, 0, sizeof(v));
    v.kind = CV_MEM;
    v.ty = ty;
    v.disp = disp;
    v.off = off;
    return v;
}

static CallVal cv_slot(const FnCode *fc, uint32_t slot, TypeId ty) {
    return cv_mem((int32_t)fc->stack_disp[slot], 0, ty);
}

static CallVal cv_slot_off(const FnCode *fc, uint32_t slot, int32_t off,
                           TypeId ty) {
    return cv_mem((int32_t)fc->stack_disp[slot], off, ty);
}

static CallVal cv_imm(uint64_t imm, TypeId ty) {
    CallVal v;
    memset(&v, 0, sizeof(v));
    v.kind = CV_IMM;
    v.ty = ty;
    v.imm = imm;
    return v;
}

static CallVal cv_addr(int32_t disp, int32_t off) {
    CallVal v;
    memset(&v, 0, sizeof(v));
    v.kind = CV_ADDR;
    v.ty = TID_U64;
    v.disp = disp;
    v.off = off;
    return v;
}

static CallVal cv_sym(uint32_t sym) {
    CallVal v;
    memset(&v, 0, sizeof(v));
    v.kind = CV_SYM;
    v.ty = TID_U64;
    v.sym = sym;
    return v;
}

static const XReg int_arg_regs[6] = {
    XRDI, XRSI, XRDX, XRCX, XR8, XR9
};

static void emit_store_gpr_chunk(NCtx *c, XReg src, XReg base, int32_t disp,
                                 uint32_t chunk) {
    if (chunk == 1u) {
        x64_mov_m8_r8(&c->a, base, disp, src);
    } else if (chunk <= 4u) {
        x64_mov_mr(&c->a, false, base, disp, src);
    } else {
        x64_mov_mr(&c->a, true, base, disp, src);
    }
}

static void emit_store_xmm_chunk(NCtx *c, uint8_t xmm, XReg base,
                                 int32_t disp, uint32_t chunk, TypeId ty) {
    if (chunk <= 4u) {
        x64_movss_store(&c->a, base, disp, xmm);
    } else if (ty == TID_F64) {
        x64_movsd_store(&c->a, base, disp, xmm);
    } else {
        x64_movq_store(&c->a, base, disp, xmm);
    }
}

static void emit_load_xmm_chunk(NCtx *c, uint8_t xmm, XReg base, int32_t disp,
                                uint32_t chunk, TypeId ty) {
    if (chunk <= 4u) {
        x64_movss_load(&c->a, xmm, base, disp);
    } else if (ty == TID_F64) {
        x64_movsd_load(&c->a, xmm, base, disp);
    } else {
        x64_movq_load(&c->a, xmm, base, disp);
    }
}

static ResolvedArg *resolve_call_args(NCtx *c, uint32_t out_area,
                                      TypeId ret_ty, const CallVal *args,
                                      uint32_t nargs, uint32_t dest_disp,
                                      int32_t dest_off, uint32_t *out_n,
                                      uint32_t *out_stack_bytes) {
    TypeSig rsig;
    uint32_t total = nargs;
    ResolvedArg *ra;
    int int_used = 0;
    int sse_used = 0;
    uint32_t stack_bytes = 0;
    uint32_t i;
    bool add_sret = false;
    if (!type_sig(c->mod, ret_ty, &rsig)) {
        nc_set_err(c, "invalid call return type");
        return NULL;
    }
    add_sret = rsig.memory;
    ra = (ResolvedArg *)calloc((size_t)(total + (add_sret ? 1u : 0u) + 1u),
                               sizeof(ResolvedArg));
    if (ra == NULL) {
        nc_set_err(c, "out of memory resolving native call");
        return NULL;
    }
    {
        uint32_t ai = 0;
        uint32_t src_i = 0;
        if (add_sret) {
            memset(&ra[ai], 0, sizeof(ResolvedArg));
            ra[ai].v = cv_addr((int32_t)dest_disp, dest_off);
            if (!type_sig(c->mod, TID_U64, &ra[ai].sig)) {
                nc_set_err(c, "invalid sret arg");
                free(ra);
                return NULL;
            }
            ai++;
        }
        for (src_i = 0; src_i < nargs; src_i++) {
            ra[ai].v = args[src_i];
            if (!type_sig(c->mod, args[src_i].ty, &ra[ai].sig)) {
                nc_set_err(c, "invalid call argument type");
                free(ra);
                return NULL;
            }
            ai++;
        }
        total = ai;
    }
    for (i = 0; i < total; i++) {
        ResolvedArg *r = &ra[i];
        int need_int = 0;
        int need_sse = 0;
        int k;
        if (r->sig.memory) {
            r->is_stack = true;
        } else {
            for (k = 0; k < r->sig.nclass; k++) {
                if (r->sig.cls[k] == AC_SSE) {
                    need_sse++;
                } else {
                    need_int++;
                }
            }
            if (int_used + need_int <= 6 && sse_used + need_sse <= 8) {
                r->is_stack = false;
            } else {
                r->is_stack = true;
            }
        }
        if (r->is_stack) {
            stack_bytes = align_up_u32(stack_bytes, 8u);
            r->stack_off = stack_bytes;
            stack_bytes += sig_stack_size(&r->sig);
        } else {
            int ij = 0;
            int sj = 0;
            for (k = 0; k < r->sig.nclass; k++) {
                if (r->sig.cls[k] == AC_SSE) {
                    r->cls[k] = (uint8_t)AC_SSE;
                    r->regs[k] = (uint8_t)sse_used;
                    sse_used++;
                    sj++;
                } else {
                    r->cls[k] = (uint8_t)AC_INT;
                    r->regs[k] = (uint8_t)int_arg_regs[int_used];
                    int_used++;
                    ij++;
                }
            }
            (void)ij;
            (void)sj;
        }
    }
    if (stack_bytes > out_area) {
        nc_set_err(c, "native call stack argument area overflow");
        free(ra);
        return NULL;
    }
    *out_n = total;
    *out_stack_bytes = stack_bytes;
    return ra;
}

static void emit_store_ret(NCtx *c, const TypeSig *sig, uint32_t dest_disp,
                           int32_t dest_off) {
    static const XReg int_ret[2] = { XRAX, XRDX };
    int int_idx = 0;
    int sse_idx = 0;
    int j;
    if (sig->memory || sig->nclass == 0) {
        return;
    }
    if (dest_disp == UINT32_MAX) {
        return;
    }
    for (j = 0; j < sig->nclass; j++) {
        uint32_t chunk = sig_chunk_size(sig, j);
        int32_t d = mem_disp(dest_disp, dest_off + j * 8);
        if (sig->cls[j] == AC_SSE) {
            uint8_t xmm = (uint8_t)sse_idx;
            sse_idx++;
            if (chunk <= 4u) {
                x64_movss_store(&c->a, XRBP, d, xmm);
            } else {
                x64_movq_store(&c->a, XRBP, d, xmm);
            }
        } else {
            XReg reg = int_ret[int_idx];
            int_idx++;
            emit_store_gpr_chunk(c, reg, XRBP, d, chunk);
        }
    }
}

static void emit_call_kind(NCtx *c, uint32_t out_area, bool use_sym,
                           uint32_t target, TypeId ret_ty,
                           const CallVal *args, uint32_t nargs,
                           uint32_t dest_disp, int32_t dest_off,
                           bool indirect, XReg target_reg) {
    uint32_t total = 0;
    uint32_t stack_bytes = 0;
    ResolvedArg *ra = resolve_call_args(c, out_area, ret_ty, args, nargs,
                                        dest_disp, dest_off, &total,
                                        &stack_bytes);
    uint32_t i;
    int sse_count = 0;
    TypeSig ret_sig;
    (void)stack_bytes;
    if (ra == NULL) {
        return;
    }
    /* Stack arguments first (uses RDI/RSI/RCX/RAX before register args are
     * loaded). */
    for (i = 0; i < total; i++) {
        ResolvedArg *r = &ra[i];
        int32_t sd = (int32_t)r->stack_off;
        if (!r->is_stack) {
            continue;
        }
        switch (r->v.kind) {
        case CV_MEM:
            emit_copy_fixed(c, XRSP, sd, XRBP, mem_disp((uint32_t)r->v.disp, r->v.off),
                            r->sig.size);
            break;
        case CV_ADDR:
            x64_lea(&c->a, XRAX, XRBP,
                    mem_disp((uint32_t)r->v.disp, r->v.off));
            x64_mov_mr(&c->a, true, XRSP, sd, XRAX);
            break;
        case CV_SYM:
            x64_lea_sym(&c->a, XRAX, r->v.sym);
            x64_mov_mr(&c->a, true, XRSP, sd, XRAX);
            break;
        case CV_IMM:
            x64_mov_ri64(&c->a, XRAX, r->v.imm);
            x64_mov_mr(&c->a, true, XRSP, sd, XRAX);
            break;
        }
    }
    /* Register arguments. */
    for (i = 0; i < total; i++) {
        ResolvedArg *r = &ra[i];
        int j;
        if (r->is_stack) {
            continue;
        }
        for (j = 0; j < r->sig.nclass; j++) {
            uint32_t chunk = sig_chunk_size(&r->sig, j);
            if (r->cls[j] == AC_SSE) {
                uint8_t xmm = r->regs[j];
                if (r->v.kind != CV_MEM) {
                    nc_set_err(c, "unsupported non-memory SSE argument");
                    free(ra);
                    return;
                }
                emit_load_xmm_chunk(c, xmm, XRBP,
                                    mem_disp((uint32_t)r->v.disp,
                                             r->v.off + j * 8),
                                    chunk, r->v.ty);
                sse_count++;
            } else {
                XReg reg = (XReg)r->regs[j];
                switch (r->v.kind) {
                case CV_MEM: {
                    int32_t d = mem_disp((uint32_t)r->v.disp,
                                         r->v.off + j * 8);
                    if (chunk == 1u) {
                        x64_movzx_r32_m8(&c->a, reg, XRBP, d);
                    } else if (chunk == 4u) {
                        x64_mov_rm(&c->a, false, reg, XRBP, d);
                    } else {
                        x64_mov_rm(&c->a, true, reg, XRBP, d);
                    }
                    break;
                }
                case CV_IMM:
                    if (r->sig.size <= 4u) {
                        x64_mov_ri32(&c->a, reg, (uint32_t)r->v.imm);
                    } else {
                        x64_mov_ri64(&c->a, reg, r->v.imm);
                    }
                    break;
                case CV_ADDR:
                    x64_lea(&c->a, reg, XRBP,
                            mem_disp((uint32_t)r->v.disp, r->v.off));
                    break;
                case CV_SYM:
                    x64_lea_sym(&c->a, reg, r->v.sym);
                    break;
                }
            }
        }
    }
    x64_mov_ri32(&c->a, XRAX, (uint32_t)sse_count);
    if (indirect) {
        x64_call_reg(&c->a, target_reg);
    } else if (use_sym) {
        x64_call_sym(&c->a, target);
    } else {
        x64_call_label(&c->a, target);
    }
    if (!type_sig(c->mod, ret_ty, &ret_sig)) {
        nc_set_err(c, "invalid call return type");
        free(ra);
        return;
    }
    emit_store_ret(c, &ret_sig, dest_disp, dest_off);
    free(ra);
}

static void emit_call_generic(NCtx *c, uint32_t out_area, bool use_sym,
                              uint32_t target, TypeId ret_ty,
                              const CallVal *args, uint32_t nargs,
                              uint32_t dest_disp, int32_t dest_off) {
    emit_call_kind(c, out_area, use_sym, target, ret_ty, args, nargs,
                   dest_disp, dest_off, false, XR11);
}

static void emit_assign_bits(NCtx *c, uint32_t dst_disp, int32_t dst_off,
                             TypeId ty, uint32_t src_disp, int32_t src_off) {
    TypeKind k;
    x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(src_disp, src_off));
    if ((size_t)ty >= c->mod->ntypes) {
        nc_set_err(c, "invalid bits destination type");
        return;
    }
    k = (TypeKind)c->mod->types[ty].kind;
    switch (k) {
    case TY_BOOL:
        x64_test_rr(&c->a, true, XRAX, XRAX);
        x64_setcc(&c->a, XCC_JNE, XRAX);
        x64_mov_m8_r8(&c->a, XRBP, mem_disp(dst_disp, dst_off), XRAX);
        break;
    case TY_I32: case TY_U32:
        x64_mov_mr(&c->a, false, XRBP, mem_disp(dst_disp, dst_off), XRAX);
        break;
    case TY_I64: case TY_U64:
        x64_mov_mr(&c->a, true, XRBP, mem_disp(dst_disp, dst_off), XRAX);
        break;
    default:
        nc_set_err(c, "invalid bits destination type kind");
        break;
    }
}

static TypeId scalar_arg_type(TypeId ty) {
    if ((size_t)ty >= 0x10000000u) {
        return TID_INVALID;
    }
    switch ((TypeKind)ty) {
    case TY_BOOL: return TID_BOOL;
    case TY_I32: case TY_U32: return TID_U32;
    case TY_I64: case TY_U64: return TID_U64;
    default: return TID_INVALID;
    }
}

static unsigned atomic_width_of(const BcModule *mod, TypeId t) {
    if ((size_t)t >= mod->ntypes) {
        return 0u;
    }
    switch ((TypeKind)mod->types[t].kind) {
    case TY_BOOL: return 8u;
    case TY_I32: case TY_U32: return 32u;
    case TY_I64: case TY_U64: return 64u;
    default: return 0u;
    }
}

/* ------------------------------------------------------------------ */
/* Incoming parameter / return handling                                 */
/* ------------------------------------------------------------------ */

typedef struct IncomingStack {
    uint32_t local_disp;
    uint32_t stack_off;
    uint32_t size;
} IncomingStack;

static bool emit_incoming_params(FnCode *fc) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    const BcFunction *fn = fc->fn;
    IncomingStack *stk;
    uint32_t nstk = 0;
    int int_used = 0;
    int sse_used = 0;
    uint32_t stack_bytes = 0;
    uint32_t k;
    stk = (IncomingStack *)calloc(fn->nparams == 0 ? 1u : fn->nparams,
                                  sizeof(IncomingStack));
    if (stk == NULL) {
        nc_set_err(c, "out of memory lowering native parameters");
        return false;
    }
    if (fc->has_sret) {
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->sret_ptr_disp, 0), XRDI);
        int_used = 1;
    }
    for (k = 0; k < fn->nparams; k++) {
        TypeId pt = fn->local_types[k];
        TypeSig sig;
        int need_int = 0;
        int need_sse = 0;
        int j;
        if (!type_sig(mod, pt, &sig)) {
            nc_set_err(c, "invalid parameter type");
            free(stk);
            return false;
        }
        if (!sig.memory) {
            for (j = 0; j < sig.nclass; j++) {
                if (sig.cls[j] == AC_SSE) {
                    need_sse++;
                } else {
                    need_int++;
                }
            }
        }
        if (sig.memory || int_used + need_int > 6 ||
            sse_used + need_sse > 8) {
            stack_bytes = align_up_u32(stack_bytes, 8u);
            stk[nstk].local_disp = fc->local_disp[k];
            stk[nstk].stack_off = stack_bytes;
            stk[nstk].size = sig.size;
            nstk++;
            stack_bytes += sig_stack_size(&sig);
            continue;
        }
        for (j = 0; j < sig.nclass; j++) {
            uint32_t chunk = sig_chunk_size(&sig, j);
            int32_t d = mem_disp(fc->local_disp[k], j * 8);
            if (sig.cls[j] == AC_SSE) {
                uint8_t xmm = (uint8_t)sse_used;
                sse_used++;
                emit_store_xmm_chunk(c, xmm, XRBP, d, chunk, pt);
            } else {
                XReg reg = int_arg_regs[int_used];
                int_used++;
                emit_store_gpr_chunk(c, reg, XRBP, d, chunk);
            }
        }
    }
    for (k = 0; k < nstk; k++) {
        emit_copy_fixed(c, XRBP, mem_disp(stk[k].local_disp, 0),
                        XRBP, (int32_t)(16u + stk[k].stack_off),
                        stk[k].size);
    }
    free(stk);
    return true;
}

static void emit_epilogue(NCtx *c) {
    x64_leave(&c->a);
    x64_ret(&c->a);
}

static void emit_return_value(FnCode *fc, uint32_t slot_disp) {
    NCtx *c = fc->c;
    const TypeSig *sig = &fc->ret_sig;
    static const XReg int_ret[2] = { XRAX, XRDX };
    int int_idx = 0;
    int sse_idx = 0;
    int j;
    if (c->track_frames) {
        x64_call_sym(&c->a, rt_sym(c, "rt_native_frame_leave"));
    }
    if (sig->memory) {
        x64_mov_rm(&c->a, true, XR10, XRBP,
                   mem_disp(fc->sret_ptr_disp, 0));
        emit_copy_fixed(c, XR10, 0, XRBP, mem_disp(slot_disp, 0), sig->size);
        x64_mov_rr(&c->a, true, XRAX, XR10);
    } else {
        for (j = 0; j < sig->nclass; j++) {
            uint32_t chunk = sig_chunk_size(sig, j);
            int32_t d = mem_disp(slot_disp, j * 8);
            if (sig->cls[j] == AC_SSE) {
                uint8_t xmm = (uint8_t)sse_idx;
                sse_idx++;
                if (chunk <= 4u) {
                    x64_movss_load(&c->a, xmm, XRBP, d);
                } else if (fc->fn->ret_type == TID_F64) {
                    x64_movsd_load(&c->a, xmm, XRBP, d);
                } else {
                    x64_movq_load(&c->a, xmm, XRBP, d);
                }
            } else {
                XReg reg = int_ret[int_idx];
                int_idx++;
                if (chunk == 1u) {
                    x64_movzx_r32_m8(&c->a, reg, XRBP, d);
                } else if (chunk == 4u) {
                    x64_mov_rm(&c->a, false, reg, XRBP, d);
                } else {
                    x64_mov_rm(&c->a, true, reg, XRBP, d);
                }
            }
        }
    }
    emit_epilogue(c);
}

static void emit_return_void(FnCode *fc) {
    NCtx *c = fc->c;
    if (c->track_frames) {
        x64_call_sym(&c->a, rt_sym(c, "rt_native_frame_leave"));
    }
    emit_epilogue(c);
}

/* ------------------------------------------------------------------ */
/* Frame layout and call-area sizing                                    */
/* ------------------------------------------------------------------ */

static uint32_t value_alloc_size(uint32_t size, uint32_t align) {
    uint32_t a = align > 8u ? align : 8u;
    if (size == 0) {
        size = 1;
    }
    return align_up_u32(size, a);
}

static uint32_t fn_frame_alloc(uint32_t *used, uint32_t size, uint32_t align) {
    uint32_t base;
    uint32_t alloc;
    if (align == 0) {
        align = 1;
    }
    alloc = value_alloc_size(size, align);
    base = align_up_u32(*used, align);
    *used = base + alloc;
    return *used;
}

static bool call_stack_bytes_for(const BcModule *mod, TypeId ret_ty,
                                 const TypeId *param_types, uint32_t nparams,
                                 uint32_t *out_bytes) {
    TypeSig rs;
    int int_used = 0;
    int sse_used = 0;
    uint32_t bytes = 0;
    uint32_t i;
    if (!type_sig(mod, ret_ty, &rs)) {
        return false;
    }
    if (rs.memory) {
        int_used = 1;
    }
    for (i = 0; i < nparams; i++) {
        TypeSig sig;
        int need_int = 0;
        int need_sse = 0;
        int k;
        if (!type_sig(mod, param_types[i], &sig)) {
            return false;
        }
        if (!sig.memory) {
            for (k = 0; k < sig.nclass; k++) {
                if (sig.cls[k] == AC_SSE) {
                    need_sse++;
                } else {
                    need_int++;
                }
            }
        }
        if (sig.memory || int_used + need_int > 6 ||
            sse_used + need_sse > 8) {
            bytes = align_up_u32(bytes, 8u);
            bytes += sig_stack_size(&sig);
        } else {
            int_used += need_int;
            sse_used += need_sse;
        }
    }
    *out_bytes = bytes;
    return true;
}

static void fn_clear(FnCode *fc) {
    analysis_free(&fc->an);
    free(fc->local_disp);
    free(fc->stack_disp);
    free(fc->stack_size);
    free(fc->pc_labels);
    memset(fc, 0, sizeof(*fc));
}

static bool fn_setup(NCtx *c, FnCode *fc, const BcFunction *fn,
                     uint32_t fn_index) {
    const BcModule *mod = c->mod;
    uint32_t used = 0;
    uint32_t i;
    uint32_t max_out = 0;
    const char *aerr = NULL;
    memset(fc, 0, sizeof(*fc));
    fc->c = c;
    fc->fn = fn;
    fc->fn_index = fn_index;
    if (!analyze_function(mod, fn, &fc->an, &aerr)) {
        nc_set_err(c, aerr != NULL ? aerr : "native stack analysis failed");
        return false;
    }
    fc->local_disp = (uint32_t *)calloc(fn->local_count == 0 ? 1u
                                                            : fn->local_count,
                                        sizeof(uint32_t));
    fc->stack_disp = (uint32_t *)calloc(fc->an.max_depth == 0 ? 1u
                                                             : fc->an.max_depth,
                                        sizeof(uint32_t));
    fc->stack_size = (uint32_t *)calloc(fc->an.max_depth == 0 ? 1u
                                                             : fc->an.max_depth,
                                        sizeof(uint32_t));
    fc->pc_labels = (uint32_t *)malloc((size_t)fn->code_len *
                                       sizeof(uint32_t));
    if (fc->local_disp == NULL || fc->stack_disp == NULL ||
        fc->stack_size == NULL || fc->pc_labels == NULL) {
        nc_set_err(c, "out of memory laying out native frame");
        return false;
    }
    for (i = 0; i < fn->code_len; i++) {
        fc->pc_labels[i] = UINT32_MAX;
    }
    for (i = 0; i < fn->local_count; i++) {
        TypeLayout tl;
        if (!layout_type(mod, fn->local_types[i], &tl)) {
            nc_set_err(c, "invalid local type layout");
            return false;
        }
        fc->local_disp[i] =
            fn_frame_alloc(&used, tl.size, tl.align);
    }
    for (i = 0; i < fc->an.max_depth; i++) {
        uint32_t best_size = 0;
        uint32_t best_align = 1;
        uint32_t pc;
        for (pc = 0; pc < fn->code_len; pc++) {
            int32_t d = fc->an.depth[pc];
            if (d < 0 || (int32_t)i >= d) {
                continue;
            }
            {
                TypeId t = fc->an.types[(size_t)pc * fc->an.max_depth + i];
                TypeLayout tl;
                if (!layout_type(mod, t, &tl)) {
                    nc_set_err(c, "invalid stack value type layout");
                    return false;
                }
                if (tl.size > best_size) {
                    best_size = tl.size;
                }
                if (tl.align > best_align) {
                    best_align = tl.align;
                }
            }
        }
        if (best_size == 0) {
            best_size = 1;
        }
        fc->stack_disp[i] =
            fn_frame_alloc(&used, best_size, best_align);
        fc->stack_size[i] =
            value_alloc_size(best_size, best_align);
    }
    fc->tmp_disp = fn_frame_alloc(&used, TMP_REGION_SIZE, 16);
    fc->sret_temp_disp = fn_frame_alloc(&used, 32u, 8u);
    if (!type_sig(mod, fn->ret_type, &fc->ret_sig)) {
        nc_set_err(c, "invalid function return type");
        return false;
    }
    fc->has_sret = fc->ret_sig.memory;
    if (fc->has_sret) {
        fc->sret_ptr_disp = fn_frame_alloc(&used, 8u, 8u);
    }
    for (i = 0; i < fn->code_len; i++) {
        const BcInstr *ins = &fn->code[(size_t)i];
        if (!fc->an.reachable[i]) {
            continue;
        }
        if (ins->op == (uint8_t)BC_CALL) {
            const BcFunction *callee = &mod->funcs[ins->operand];
            uint32_t cb = 0;
            if (!call_stack_bytes_for(mod, callee->ret_type,
                                      callee->local_types, callee->nparams,
                                      &cb)) {
                nc_set_err(c, "invalid callee signature");
                return false;
            }
            if (cb > max_out) {
                max_out = cb;
            }
        } else if (ins->op == (uint8_t)BC_CALL_INDIRECT) {
            const BcTypeDef *ftd;
            uint32_t cb = 0;
            if (ins->operand >= mod->ntypes) {
                nc_set_err(c, "invalid indirect call signature");
                return false;
            }
            ftd = &mod->types[ins->operand];
            if (!call_stack_bytes_for(mod, ftd->base, ftd->field_types,
                                      ftd->nfields, &cb)) {
                nc_set_err(c, "invalid indirect callee signature");
                return false;
            }
            if (cb > max_out) {
                max_out = cb;
            }
        } else if (ins->op == (uint8_t)BC_CALL_FN) {
            const BcTypeDef *ftd;
            TypeLayout rtl;
            if (ins->operand >= mod->ntypes ||
                mod->types[ins->operand].kind != (uint32_t)TY_FN) {
                nc_set_err(c, "invalid closure call signature");
                return false;
            }
            ftd = &mod->types[ins->operand];
            if (ftd->nfields > fc->cl_args_max) {
                fc->cl_args_max = ftd->nfields;
            }
            if (ftd->base != (TypeId)TID_VOID) {
                if (!layout_type(mod, ftd->base, &rtl)) {
                    nc_set_err(c, "invalid closure return layout");
                    return false;
                }
                if (rtl.size > fc->cl_ret_size) {
                    fc->cl_ret_size = rtl.size;
                }
                if (rtl.align > fc->cl_ret_align) {
                    fc->cl_ret_align = rtl.align;
                }
            }
        }
    }
    fc->cl_args_disp = fn_frame_alloc(
        &used, (uint32_t)(fc->cl_args_max == 0 ? 1u : fc->cl_args_max) * 8u,
        8u);
    fc->cl_ret_disp = fn_frame_alloc(
        &used, fc->cl_ret_size == 0 ? 1u : fc->cl_ret_size,
        fc->cl_ret_align == 0 ? 1u : fc->cl_ret_align);
    used = align_up_u32(used, 16u);
    fc->used_before_out = used;
    fc->out_area = align_up_u32(max_out, 16u);
    if ((uint64_t)used + (uint64_t)fc->out_area > 0x7FFF0000u) {
        nc_set_err(c, "native function frame too large");
        return false;
    }
    fc->frame_size = used + fc->out_area;
    return true;
}

static void emit_prologue(FnCode *fc) {
    NCtx *c = fc->c;
    x64_push(&c->a, XRBP);
    x64_mov_rr(&c->a, true, XRBP, XRSP);
    x64_alu_ri32(&c->a, 5u, true, XRSP, (int32_t)fc->frame_size);
}

static void emit_frame_zero(FnCode *fc) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    uint32_t i;
    if (!emit_incoming_params(fc)) {
        return;
    }
    for (i = fc->fn->nparams; i < fc->fn->local_count; i++) {
        TypeLayout tl;
        if (!layout_type(mod, fc->fn->local_types[i], &tl)) {
            nc_set_err(c, "invalid local layout");
            return;
        }
        emit_zero_mem(c, XRBP, mem_disp(fc->local_disp[i], 0),
                      value_alloc_size(tl.size, tl.align));
    }
    for (i = 0; i < fc->an.max_depth; i++) {
        emit_zero_mem(c, XRBP, mem_disp(fc->stack_disp[i], 0),
                      fc->stack_size[i]);
    }
    emit_zero_mem(c, XRBP, mem_disp(fc->tmp_disp, 0), TMP_REGION_SIZE);
    emit_zero_mem(c, XRBP, mem_disp(fc->sret_temp_disp, 0), 32u);
}

static void emit_frame_enter(FnCode *fc) {
    NCtx *c = fc->c;
    if (!c->track_frames) {
        return;
    }
    x64_lea_sym(&c->a, XRDI, c->funcname_syms[fc->fn_index]);
    x64_lea_sym(&c->a, XRSI, c->srcpath_sym);
    x64_call_sym(&c->a, rt_sym(c, "rt_native_frame_enter"));
}

/* ------------------------------------------------------------------ */
/* Generic value / arithmetic helpers                                   */
/* ------------------------------------------------------------------ */

static void emit_cond_trap(NCtx *c, XCond ok_cond, uint32_t trap) {
    uint32_t ok = x64_new_label(&c->a);
    x64_jcc_label(&c->a, ok_cond, ok);
    emit_trap(c, trap);
    x64_bind_label(&c->a, ok);
}

static void emit_zero_value(NCtx *c, uint32_t disp, int32_t off, TypeId ty) {
    TypeLayout tl;
    if (!layout_type(c->mod, ty, &tl)) {
        nc_set_err(c, "invalid zero value type");
        return;
    }
    emit_zero_mem(c, XRBP, mem_disp(disp, off), tl.size);
}

static void emit_copy_value(NCtx *c, uint32_t dst_disp, int32_t dst_off,
                            uint32_t src_disp, int32_t src_off, TypeId ty) {
    TypeLayout tl;
    if (!layout_type(c->mod, ty, &tl)) {
        nc_set_err(c, "invalid value copy type");
        return;
    }
    emit_copy_fixed(c, XRBP, mem_disp(dst_disp, dst_off),
                    XRBP, mem_disp(src_disp, src_off), tl.size);
}

static void emit_store_int_result(NCtx *c, uint32_t dst_disp, bool is64,
                                  XReg src) {
    if (is64) {
        x64_mov_mr(&c->a, true, XRBP, mem_disp(dst_disp, 0), src);
    } else {
        x64_mov_mr(&c->a, false, XRBP, mem_disp(dst_disp, 0), src);
    }
}

static void emit_bool_store_from_flags(NCtx *c, XCond cond, uint32_t dst_disp) {
    x64_mov_ri32(&c->a, XRAX, 0);
    x64_setcc(&c->a, cond, XRAX);
    x64_mov_m8_r8(&c->a, XRBP, mem_disp(dst_disp, 0), XRAX);
}

static void emit_neg_int(NCtx *c, bool is64, bool nocheck, uint32_t disp) {
    x64_mov_rm(&c->a, is64, XRAX, XRBP, mem_disp(disp, 0));
    x64_neg(&c->a, is64, XRAX);
    if (!nocheck) {
        emit_cond_trap(c, XCC_JNO, (uint32_t)RT_TRAP_R0002);
    }
    emit_store_int_result(c, disp, is64, XRAX);
}

static bool int_op_class(BcOp op, bool *is64, bool *is_signed, bool *is_cmp,
                         TypeId *bt) {
    if (!binary_type(op, bt, is_cmp)) {
        return false;
    }
    *is64 = (*bt == TID_I64 || *bt == TID_U64);
    *is_signed = (*bt == TID_I32 || *bt == TID_I64);
    return true;
}

static void emit_int_binop(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    BcOp op = (BcOp)ins->op;
    uint32_t lhs_disp = fc->stack_disp[(uint32_t)(d - 2)];
    uint32_t rhs_disp = fc->stack_disp[(uint32_t)(d - 1)];
    uint32_t dst_disp = lhs_disp;
    bool is64 = false;
    bool is_signed = false;
    bool is_cmp = false;
    TypeId bt = TID_VOID;
    bool nocheck = (ins->operand & BC_OPF_NOCHECK) != 0;
    if (!int_op_class(op, &is64, &is_signed, &is_cmp, &bt)) {
        nc_set_err(c, "invalid integer binary opcode");
        return;
    }
    if (is_cmp) {
        XCond cond = XCC_JE;
        x64_mov_rm(&c->a, is64, XRAX, XRBP, mem_disp(lhs_disp, 0));
        x64_mov_rm(&c->a, is64, XRCX, XRBP, mem_disp(rhs_disp, 0));
        x64_cmp_rr(&c->a, is64, XRAX, XRCX);
        switch (op) {
        case BC_EQ_I32: case BC_EQ_I64:
        case BC_EQ_U32: case BC_EQ_U64: cond = XCC_JE; break;
        case BC_NE_I32: case BC_NE_I64:
        case BC_NE_U32: case BC_NE_U64: cond = XCC_JNE; break;
        case BC_LT_I32: case BC_LT_I64: cond = XCC_JL; break;
        case BC_LE_I32: case BC_LE_I64: cond = XCC_JLE; break;
        case BC_GT_I32: case BC_GT_I64: cond = XCC_JG; break;
        case BC_GE_I32: case BC_GE_I64: cond = XCC_JGE; break;
        case BC_LT_U32: case BC_LT_U64: cond = XCC_JB; break;
        case BC_LE_U32: case BC_LE_U64: cond = XCC_JBE; break;
        case BC_GT_U32: case BC_GT_U64: cond = XCC_JA; break;
        default: cond = XCC_JAE; break;
        }
        emit_bool_store_from_flags(c, cond, dst_disp);
        return;
    }
    /* Bitwise and shift operations. */
    switch (op) {
    case BC_AND_I32: case BC_AND_I64:
    case BC_AND_U32: case BC_AND_U64:
    case BC_OR_I32: case BC_OR_I64:
    case BC_OR_U32: case BC_OR_U64:
    case BC_XOR_I32: case BC_XOR_I64:
    case BC_XOR_U32: case BC_XOR_U64: {
        uint8_t opcode = 0x21u;
        if (op == BC_OR_I32 || op == BC_OR_I64 ||
            op == BC_OR_U32 || op == BC_OR_U64) {
            opcode = 0x09u;
        } else if (op == BC_XOR_I32 || op == BC_XOR_I64 ||
                   op == BC_XOR_U32 || op == BC_XOR_U64) {
            opcode = 0x31u;
        }
        x64_mov_rm(&c->a, is64, XRAX, XRBP, mem_disp(lhs_disp, 0));
        x64_mov_rm(&c->a, is64, XRCX, XRBP, mem_disp(rhs_disp, 0));
        x64_alu_rr(&c->a, opcode, is64, XRAX, XRCX);
        emit_store_int_result(c, dst_disp, is64, XRAX);
        return;
    }
    case BC_SHL_I32: case BC_SHL_I64:
    case BC_SHL_U32: case BC_SHL_U64:
    case BC_SHR_I32: case BC_SHR_I64:
    case BC_SHR_U32: case BC_SHR_U64: {
        uint8_t ext = 4u;
        bool is_shr = op == BC_SHR_I32 || op == BC_SHR_I64 ||
                      op == BC_SHR_U32 || op == BC_SHR_U64;
        if (is_shr) {
            ext = is_signed ? 7u : 5u;
        }
        x64_mov_rm(&c->a, is64, XRAX, XRBP, mem_disp(lhs_disp, 0));
        x64_mov_rm(&c->a, is64, XRCX, XRBP, mem_disp(rhs_disp, 0));
        x64_cmp_ri32(&c->a, is64, XRCX, is64 ? 64 : 32);
        emit_cond_trap(c, XCC_JB, (uint32_t)RT_TRAP_R0002);
        x64_shift_cl(&c->a, ext, is64, XRAX);
        emit_store_int_result(c, dst_disp, is64, XRAX);
        return;
    }
    default:
        break;
    }
    /* Add/sub/mul/div/mod. */
    {
        int kind = 0; /* 0 add, 1 sub, 2 mul, 3 div, 4 mod */
        switch (op) {
        case BC_ADD_I32: case BC_ADD_I64:
        case BC_ADD_U32: case BC_ADD_U64: kind = 0; break;
        case BC_SUB_I32: case BC_SUB_I64:
        case BC_SUB_U32: case BC_SUB_U64: kind = 1; break;
        case BC_MUL_I32: case BC_MUL_I64:
        case BC_MUL_U32: case BC_MUL_U64: kind = 2; break;
        case BC_DIV_I32: case BC_DIV_I64:
        case BC_DIV_U32: case BC_DIV_U64: kind = 3; break;
        case BC_MOD_I32: case BC_MOD_I64:
        case BC_MOD_U32: case BC_MOD_U64: kind = 4; break;
        default:
            nc_set_err(c, "invalid integer arithmetic opcode");
            return;
        }
        x64_mov_rm(&c->a, is64, XRAX, XRBP, mem_disp(lhs_disp, 0));
        x64_mov_rm(&c->a, is64, XRCX, XRBP, mem_disp(rhs_disp, 0));
        if (kind <= 2) {
            if (kind == 0) {
                x64_alu_rr(&c->a, 0x01u, is64, XRAX, XRCX);
            } else if (kind == 1) {
                x64_alu_rr(&c->a, 0x29u, is64, XRAX, XRCX);
            } else {
                x64_imul_rr(&c->a, is64, XRAX, XRCX);
            }
            if (is_signed && !nocheck) {
                emit_cond_trap(c, XCC_JNO, (uint32_t)RT_TRAP_R0002);
            }
            emit_store_int_result(c, dst_disp, is64, XRAX);
            return;
        }
        /* Division / modulo. */
        if (!nocheck) {
            x64_test_rr(&c->a, is64, XRCX, XRCX);
            emit_cond_trap(c, XCC_JNE,
                           kind == 3 ? (uint32_t)RT_TRAP_R0001_DIV
                                     : (uint32_t)RT_TRAP_R0001_MOD);
            if (is_signed) {
                uint32_t ok = x64_new_label(&c->a);
                if (is64) {
                    x64_mov_ri64(&c->a, XR10, UINT64_C(0x8000000000000000));
                    x64_cmp_rr(&c->a, true, XRAX, XR10);
                } else {
                    x64_cmp_ri32(&c->a, false, XRAX, INT32_MIN);
                }
                x64_jcc_label(&c->a, XCC_JNE, ok);
                x64_cmp_ri32(&c->a, is64, XRCX, -1);
                x64_jcc_label(&c->a, XCC_JNE, ok);
                emit_trap(c, (uint32_t)RT_TRAP_R0002);
                x64_bind_label(&c->a, ok);
            }
        }
        if (is_signed) {
            if (is64) {
                x64_cqo(&c->a);
                x64_idiv(&c->a, true, XRCX);
            } else {
                x64_cdq(&c->a);
                x64_idiv(&c->a, false, XRCX);
            }
        } else {
            x64_alu_rr(&c->a, 0x31u, false, XRDX, XRDX);
            x64_div(&c->a, is64, XRCX);
        }
        emit_store_int_result(c, dst_disp, is64,
                              kind == 3 ? XRAX : XRDX);
    }
}

static void emit_float_binop(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    BcOp op = (BcOp)ins->op;
    uint32_t lhs_disp = fc->stack_disp[(uint32_t)(d - 2)];
    uint32_t rhs_disp = fc->stack_disp[(uint32_t)(d - 1)];
    uint32_t dst_disp = lhs_disp;
    bool is32 = op == BC_ADD_F32 || op == BC_SUB_F32 ||
                op == BC_MUL_F32 || op == BC_DIV_F32 ||
                op == BC_EQ_F32 || op == BC_NE_F32 ||
                op == BC_LT_F32 || op == BC_LE_F32 ||
                op == BC_GT_F32 || op == BC_GE_F32;
    bool is_cmp = !(op == BC_ADD_F32 || op == BC_SUB_F32 ||
                    op == BC_MUL_F32 || op == BC_DIV_F32 ||
                    op == BC_ADD_F64 || op == BC_SUB_F64 ||
                    op == BC_MUL_F64 || op == BC_DIV_F64);
    if (is32) {
        x64_movss_load(&c->a, 0, XRBP, mem_disp(lhs_disp, 0));
        x64_movss_load(&c->a, 1, XRBP, mem_disp(rhs_disp, 0));
    } else {
        x64_movsd_load(&c->a, 0, XRBP, mem_disp(lhs_disp, 0));
        x64_movsd_load(&c->a, 1, XRBP, mem_disp(rhs_disp, 0));
    }
    if (is_cmp) {
        XCond cond;
        if (is32) {
            x64_ucomiss(&c->a, 0, 1);
        } else {
            x64_ucomisd(&c->a, 0, 1);
        }
        switch (op) {
        case BC_EQ_F32: case BC_EQ_F64:
            x64_mov_ri32(&c->a, XRAX, 0);
            x64_mov_ri32(&c->a, XRDX, 0);
            x64_setcc(&c->a, XCC_JE, XRAX);
            x64_setcc(&c->a, XCC_JNP, XRDX);
            x64_alu_rr(&c->a, 0x21u, false, XRAX, XRDX);
            break;
        case BC_NE_F32: case BC_NE_F64:
            x64_mov_ri32(&c->a, XRAX, 0);
            x64_mov_ri32(&c->a, XRDX, 0);
            x64_setcc(&c->a, XCC_JNE, XRAX);
            x64_setcc(&c->a, XCC_JP, XRDX);
            x64_alu_rr(&c->a, 0x09u, false, XRAX, XRDX);
            break;
        case BC_LT_F32: case BC_LT_F64:
            x64_mov_ri32(&c->a, XRAX, 0);
            x64_mov_ri32(&c->a, XRDX, 0);
            x64_setcc(&c->a, XCC_JB, XRAX);
            x64_setcc(&c->a, XCC_JNP, XRDX);
            x64_alu_rr(&c->a, 0x21u, false, XRAX, XRDX);
            break;
        case BC_LE_F32: case BC_LE_F64:
            x64_mov_ri32(&c->a, XRAX, 0);
            x64_mov_ri32(&c->a, XRDX, 0);
            x64_setcc(&c->a, XCC_JBE, XRAX);
            x64_setcc(&c->a, XCC_JNP, XRDX);
            x64_alu_rr(&c->a, 0x21u, false, XRAX, XRDX);
            break;
        case BC_GT_F32: case BC_GT_F64:
            cond = XCC_JA;
            emit_bool_store_from_flags(c, cond, dst_disp);
            return;
        default:
            cond = XCC_JAE;
            emit_bool_store_from_flags(c, cond, dst_disp);
            return;
        }
        x64_mov_m8_r8(&c->a, XRBP, mem_disp(dst_disp, 0), XRAX);
        return;
    }
    {
        uint8_t prefix = is32 ? 0xF3u : 0xF2u;
        uint8_t opcode = 0x58u;
        switch (op) {
        case BC_SUB_F32: case BC_SUB_F64: opcode = 0x5Cu; break;
        case BC_MUL_F32: case BC_MUL_F64: opcode = 0x59u; break;
        case BC_DIV_F32: case BC_DIV_F64: opcode = 0x5Eu; break;
        default: opcode = 0x58u; break;
        }
        x64_sse_arith(&c->a, prefix, opcode, 0, 1);
        if (is32) {
            uint32_t ok = x64_new_label(&c->a);
            x64_ucomiss(&c->a, 0, 0);
            x64_jcc_label(&c->a, XCC_JNP, ok);
            x64_mov_ri32(&c->a, XRAX, UINT32_C(0x7FC00000));
            x64_movd_xmm_gpr(&c->a, 0, XRAX);
            x64_bind_label(&c->a, ok);
            x64_movss_store(&c->a, XRBP, mem_disp(dst_disp, 0), 0);
        } else {
            uint32_t ok = x64_new_label(&c->a);
            x64_ucomisd(&c->a, 0, 0);
            x64_jcc_label(&c->a, XCC_JNP, ok);
            x64_mov_ri64(&c->a, XRAX, UINT64_C(0x7FF8000000000000));
            x64_movq_xmm_gpr(&c->a, 0, XRAX);
            x64_bind_label(&c->a, ok);
            x64_movsd_store(&c->a, XRBP, mem_disp(dst_disp, 0), 0);
        }
    }
}

static void emit_float_to_int(NCtx *c, TypeKind dk, uint32_t disp) {
    X64Asm *as = &c->a;
    uint32_t not_nan = x64_new_label(as);
    uint32_t done = x64_new_label(as);
    x64_ucomisd(as, 0, 0);
    x64_jcc_label(as, XCC_JNP, not_nan);
    x64_alu_rr(as, 0x31u, false, XRAX, XRAX);
    x64_jmp_label(as, done);
    x64_bind_label(as, not_nan);
    if (dk == TY_I32) {
        uint32_t not_lo = x64_new_label(as);
        uint32_t in_range = x64_new_label(as);
        x64_mov_ri64(as, XRAX, UINT64_C(0xC1E0000000000000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JAE, not_lo);
        x64_mov_ri32(as, XRAX, UINT32_C(0x80000000));
        x64_jmp_label(as, done);
        x64_bind_label(as, not_lo);
        x64_mov_ri64(as, XRAX, UINT64_C(0x41DFFFFFFFC00000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JBE, in_range);
        x64_mov_ri32(as, XRAX, UINT32_C(0x7FFFFFFF));
        x64_jmp_label(as, done);
        x64_bind_label(as, in_range);
        x64_cvttsd2si(as, false, XRAX, 0);
    } else if (dk == TY_U32) {
        uint32_t pos = x64_new_label(as);
        uint32_t in_range = x64_new_label(as);
        x64_alu_rr(as, 0x31u, false, XRAX, XRAX);
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JA, pos);
        x64_alu_rr(as, 0x31u, false, XRAX, XRAX);
        x64_jmp_label(as, done);
        x64_bind_label(as, pos);
        x64_mov_ri64(as, XRAX, UINT64_C(0x41EFFFFFFFE00000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JBE, in_range);
        x64_mov_ri32(as, XRAX, UINT32_MAX);
        x64_jmp_label(as, done);
        x64_bind_label(as, in_range);
        x64_cvttsd2si(as, true, XRAX, 0);
    } else if (dk == TY_I64) {
        uint32_t not_lo = x64_new_label(as);
        uint32_t in_range = x64_new_label(as);
        x64_mov_ri64(as, XRAX, UINT64_C(0xC3E0000000000000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JAE, not_lo);
        x64_mov_ri64(as, XRAX, UINT64_C(0x8000000000000000));
        x64_jmp_label(as, done);
        x64_bind_label(as, not_lo);
        x64_mov_ri64(as, XRAX, UINT64_C(0x43E0000000000000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JB, in_range);
        x64_mov_ri64(as, XRAX, UINT64_C(0x7FFFFFFFFFFFFFFF));
        x64_jmp_label(as, done);
        x64_bind_label(as, in_range);
        x64_cvttsd2si(as, true, XRAX, 0);
    } else {
        uint32_t pos = x64_new_label(as);
        uint32_t not_huge = x64_new_label(as);
        uint32_t in_range = x64_new_label(as);
        x64_alu_rr(as, 0x31u, false, XRAX, XRAX);
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JA, pos);
        x64_alu_rr(as, 0x31u, false, XRAX, XRAX);
        x64_jmp_label(as, done);
        x64_bind_label(as, pos);
        x64_mov_ri64(as, XRAX, UINT64_C(0x43F0000000000000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JB, not_huge);
        x64_mov_ri64(as, XRAX, UINT64_C(0xFFFFFFFFFFFFFFFF));
        x64_jmp_label(as, done);
        x64_bind_label(as, not_huge);
        x64_mov_ri64(as, XRAX, UINT64_C(0x43E0000000000000));
        x64_movq_xmm_gpr(as, 1, XRAX);
        x64_ucomisd(as, 0, 1);
        x64_jcc_label(as, XCC_JB, in_range);
        x64_sse_arith(as, 0xF2u, 0x5Cu, 0, 1);
        x64_cvttsd2si(as, true, XRAX, 0);
        x64_mov_ri64(as, XRCX, UINT64_C(0x8000000000000000));
        x64_alu_rr(as, 0x09u, true, XRAX, XRCX);
        x64_jmp_label(as, done);
        x64_bind_label(as, in_range);
        x64_cvttsd2si(as, true, XRAX, 0);
    }
    x64_bind_label(as, done);
    if (dk == TY_I32 || dk == TY_U32) {
        x64_mov_mr(as, false, XRBP, mem_disp(disp, 0), XRAX);
    } else {
        x64_mov_mr(as, true, XRBP, mem_disp(disp, 0), XRAX);
    }
}

static void emit_load_raw_integer(NCtx *c, TypeKind sk, uint32_t disp) {
    switch (sk) {
    case TY_BOOL:
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(disp, 0));
        break;
    case TY_I32:
        x64_movsxd_r64_m32(&c->a, XRAX, XRBP, mem_disp(disp, 0));
        break;
    case TY_U32:
        x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(disp, 0));
        break;
    default:
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(disp, 0));
        break;
    }
}

static void emit_canonical_nan_xmm0(NCtx *c, bool is32) {
    uint32_t ok = x64_new_label(&c->a);
    if (is32) {
        x64_ucomiss(&c->a, 0, 0);
    } else {
        x64_ucomisd(&c->a, 0, 0);
    }
    x64_jcc_label(&c->a, XCC_JNP, ok);
    if (is32) {
        x64_mov_ri32(&c->a, XRAX, UINT32_C(0x7FC00000));
        x64_movd_xmm_gpr(&c->a, 0, XRAX);
    } else {
        x64_mov_ri64(&c->a, XRAX, UINT64_C(0x7FF8000000000000));
        x64_movq_xmm_gpr(&c->a, 0, XRAX);
    }
    x64_bind_label(&c->a, ok);
}

static void emit_unsigned64_to_float(NCtx *c, bool is32) {
    X64Asm *as = &c->a;
    uint32_t small = x64_new_label(as);
    uint32_t done = x64_new_label(as);
    x64_test_rr(as, true, XRAX, XRAX);
    x64_jcc_label(as, XCC_JGE, small);
    x64_mov_rr(as, true, XRCX, XRAX);
    x64_shift_imm8(as, 5u, true, XRCX, 1u);
    x64_mov_rr(as, true, XRDX, XRAX);
    x64_alu_ri32(as, 4u, true, XRDX, 1);
    x64_alu_rr(as, 0x09u, true, XRCX, XRDX);
    if (is32) {
        x64_cvtsi2ss(as, true, 0, XRCX);
        x64_sse_arith(as, 0xF3u, 0x58u, 0, 0);
    } else {
        x64_cvtsi2sd(as, true, 0, XRCX);
        x64_sse_arith(as, 0xF2u, 0x58u, 0, 0);
    }
    x64_jmp_label(as, done);
    x64_bind_label(as, small);
    if (is32) {
        x64_cvtsi2ss(as, true, 0, XRAX);
    } else {
        x64_cvtsi2sd(as, true, 0, XRAX);
    }
    x64_bind_label(as, done);
}

static void emit_cast_at(FnCode *fc, uint32_t pc, const BcInstr *ins,
                         int32_t d) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    TypeId src = stack_type_before(&fc->an, pc, (uint32_t)d, d - 1);
    TypeId dst = (TypeId)ins->operand;
    TypeKind sk;
    TypeKind dk;
    uint32_t disp = fc->stack_disp[(uint32_t)(d - 1)];
    if (src == TID_INVALID || (size_t)dst >= mod->ntypes) {
        nc_set_err(c, "invalid cast types");
        return;
    }
    sk = (TypeKind)mod->types[src].kind;
    dk = (TypeKind)mod->types[dst].kind;
    if (dk == TY_PTR || dk == TY_PTR_MUT) {
        if (sk == TY_SLICE_SHARED || sk == TY_SLICE_MUT ||
            sk == TY_REF_SHARED || sk == TY_REF_MUT ||
            sk == TY_PTR || sk == TY_PTR_MUT) {
            return;
        }
        nc_set_err(c, "invalid pointer cast source");
        return;
    }
    if (dk != TY_I32 && dk != TY_I64 && dk != TY_U32 &&
        dk != TY_U64 && dk != TY_F32 && dk != TY_F64) {
        nc_set_err(c, "invalid cast target");
        return;
    }
    if (sk == TY_F32 || sk == TY_F64) {
        if (sk == TY_F32 && dk == TY_F32) {
            return;
        }
        if (sk == TY_F64 && dk == TY_F64) {
            return;
        }
        if (sk == TY_F32) {
            x64_movss_load(&c->a, 0, XRBP, mem_disp(disp, 0));
            if (dk == TY_F64) {
                x64_cvtss2sd(&c->a, 0, 0);
                emit_canonical_nan_xmm0(c, false);
                x64_movsd_store(&c->a, XRBP, mem_disp(disp, 0), 0);
            } else {
                x64_cvtss2sd(&c->a, 0, 0);
                emit_float_to_int(c, dk, disp);
            }
        } else {
            x64_movsd_load(&c->a, 0, XRBP, mem_disp(disp, 0));
            if (dk == TY_F32) {
                x64_cvtsd2ss(&c->a, 0, 0);
                emit_canonical_nan_xmm0(c, true);
                x64_movss_store(&c->a, XRBP, mem_disp(disp, 0), 0);
            } else {
                emit_float_to_int(c, dk, disp);
            }
        }
        return;
    }
    if (sk != TY_BOOL && sk != TY_I32 && sk != TY_I64 &&
        sk != TY_U32 && sk != TY_U64) {
        nc_set_err(c, "invalid cast source");
        return;
    }
    emit_load_raw_integer(c, sk, disp);
    if (dk == TY_F32 || dk == TY_F64) {
        bool is32 = dk == TY_F32;
        if (sk == TY_U64) {
            emit_unsigned64_to_float(c, is32);
        } else if (is32) {
            x64_cvtsi2ss(&c->a, true, 0, XRAX);
        } else {
            x64_cvtsi2sd(&c->a, true, 0, XRAX);
        }
        if (is32) {
            x64_movss_store(&c->a, XRBP, mem_disp(disp, 0), 0);
        } else {
            x64_movsd_store(&c->a, XRBP, mem_disp(disp, 0), 0);
        }
        return;
    }
    if (dk == TY_I32 || dk == TY_U32) {
        x64_mov_mr(&c->a, false, XRBP, mem_disp(disp, 0), XRAX);
    } else {
        x64_mov_mr(&c->a, true, XRBP, mem_disp(disp, 0), XRAX);
    }
}

static void emit_str_eq_ne(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    uint32_t base = (uint32_t)(d - 2);
    uint32_t bdisp = fc->stack_disp[base];
    CallVal args[4];
    args[0] = cv_slot_off(fc, base, 0, TID_U64);
    args[1] = cv_slot_off(fc, base, 8, TID_U32);
    args[2] = cv_slot_off(fc, base + 1u, 0, TID_U64);
    args[3] = cv_slot_off(fc, base + 1u, 8, TID_U32);
    emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_str_eq"),
                      TID_BOOL, args, 4u, bdisp, 0);
    if ((BcOp)ins->op == BC_NE_STR) {
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(bdisp, 0));
        x64_alu_ri32(&c->a, 6u, false, XRAX, 1);
        x64_mov_m8_r8(&c->a, XRBP, mem_disp(bdisp, 0), XRAX);
    }
}

static void emit_str_cmp(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    uint32_t base = (uint32_t)(d - 2);
    uint32_t bdisp = fc->stack_disp[base];
    CallVal args[4];
    XCond cond;
    args[0] = cv_slot_off(fc, base, 0, TID_U64);
    args[1] = cv_slot_off(fc, base, 8, TID_U32);
    args[2] = cv_slot_off(fc, base + 1u, 0, TID_U64);
    args[3] = cv_slot_off(fc, base + 1u, 8, TID_U32);
    emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_str_cmp"),
                      TID_I32, args, 4u, bdisp, 0);
    x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(bdisp, 0));
    x64_cmp_ri32(&c->a, false, XRAX, 0);
    switch ((BcOp)ins->op) {
    case BC_LT_STR: cond = XCC_JL; break;
    case BC_LE_STR: cond = XCC_JLE; break;
    case BC_GT_STR: cond = XCC_JG; break;
    default: cond = XCC_JGE; break;
    }
    emit_bool_store_from_flags(c, cond, bdisp);
}

static void emit_str_result_to_slot(NCtx *c, FnCode *fc, uint32_t slot) {
    uint32_t sdisp = fc->stack_disp[slot];
    x64_mov_rm(&c->a, true, XRAX, XRBP,
               mem_disp(fc->tmp_disp, TMP_STR_PTR));
    x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
    x64_mov_rm(&c->a, false, XRAX, XRBP,
               mem_disp(fc->tmp_disp, TMP_STR_LEN));
    x64_mov_mr(&c->a, false, XRBP, mem_disp(sdisp, 8), XRAX);
}

static const char *str_from_fn_name(TypeId src, bool fmt) {
    switch ((TypeKind)src) {
    case TY_BOOL: return fmt ? "rt_str_fmt_bool" : "rt_str_from_bool";
    case TY_I32: return fmt ? "rt_str_fmt_i32" : "rt_str_from_i32";
    case TY_I64: return fmt ? "rt_str_fmt_i64" : "rt_str_from_i64";
    case TY_U32: return fmt ? "rt_str_fmt_u32" : "rt_str_from_u32";
    case TY_U64: return fmt ? "rt_str_fmt_u64" : "rt_str_from_u64";
    case TY_F32: return fmt ? "rt_str_fmt_f32" : "rt_str_from_f32";
    case TY_F64: return fmt ? "rt_str_fmt_f64" : "rt_str_from_f64";
    default: return NULL;
    }
}

static void emit_str_from(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    uint32_t slot = (uint32_t)(d - 1);
    TypeId src = (TypeId)ins->operand;
    uint64_t spec = ins->imm;
    CallVal args[5];
    uint32_t nargs = 0;
    const char *fnname = NULL;
    if (src == TID_STR) {
        fnname = "rt_str_fmt_str";
        args[nargs++] = cv_slot_off(fc, slot, 0, TID_U64);
        args[nargs++] = cv_slot_off(fc, slot, 8, TID_U32);
        args[nargs++] = cv_imm(spec, TID_U64);
        args[nargs++] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_PTR);
        args[nargs++] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_LEN);
    } else {
        fnname = str_from_fn_name(src, spec != 0u);
        if (fnname == NULL) {
            nc_set_err(c, "invalid str_from source type");
            return;
        }
        args[nargs++] = cv_slot(fc, slot, src);
        if (spec != 0u) {
            args[nargs++] = cv_imm(spec, TID_U64);
        }
        args[nargs++] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_PTR);
        args[nargs++] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_LEN);
    }
    emit_call_generic(c, fc->out_area, true, rt_sym(c, fnname), TID_VOID,
                      args, nargs, UINT32_MAX, 0);
    emit_str_result_to_slot(c, fc, slot);
}

static void emit_builtin_call(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    BuiltinId bid = (BuiltinId)ins->operand;
    uint32_t np = 0;
    TypeId rty = TID_VOID;
    uint32_t base;
    TypeId h;
    TypeId t;
    uint32_t aux;
    uint32_t bdisp;
    CallVal args[6];
    if (!bc_builtin_shape(mod, ins->operand, ins->imm, &np, &rty) ||
        np > 4u || d < (int32_t)np) {
        nc_set_err(c, "invalid builtin shape");
        return;
    }
    base = (uint32_t)(d - (int32_t)np);
    bdisp = fc->stack_disp[base];
    h = (TypeId)BC_BUILTIN_IMM_H(ins->imm);
    aux = BC_BUILTIN_IMM_AUX(ins->imm);
    t = (bc_builtin_is_generic_shape(ins->operand) &&
         bid != BI_ATOMIC_FENCE_ORD)
            ? bc_handle_payload(mod, h)
            : TID_INVALID;
    switch (bid) {
    case BI_PRINT_I32:
        args[0] = cv_slot(fc, base, TID_I32);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_i32"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_I64:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_i64"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_U32:
        args[0] = cv_slot(fc, base, TID_U32);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_u32"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_U64:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_u64"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_F32:
        args[0] = cv_slot(fc, base, TID_F32);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_f32"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_F64:
        args[0] = cv_slot(fc, base, TID_F64);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_f64"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_STR:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_str"),
                          TID_VOID, args, 2u, UINT32_MAX, 0);
        break;
    case BI_PRINT_BOOL:
        args[0] = cv_slot(fc, base, TID_BOOL);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_bool"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_PRINT_NL:
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_print_nl"),
                          TID_VOID, NULL, 0u, UINT32_MAX, 0);
        break;
    case BI_CHAN_CREATE: {
        TypeLayout tl;
        if (!layout_type(mod, t, &tl)) {
            nc_set_err(c, "invalid channel payload layout");
            return;
        }
        args[0] = cv_slot(fc, base, TID_I32);
        args[1] = cv_imm(tl.size, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_chan_create_typed"), TID_U64,
                          args, 2u, bdisp, 0);
        break;
    }
    case BI_CHAN_SEND:
    case BI_CHAN_TRY_SEND:
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_addr((int32_t)fc->stack_disp[base + 1u], 0);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, bid == BI_CHAN_SEND
                                        ? "rt_chan_send_bytes"
                                        : "rt_chan_try_send_bytes"),
                          TID_BOOL, args, 2u, bdisp, 0);
        break;
    case BI_CHAN_RECV:
    case BI_CHAN_TRY_RECV:
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, bid == BI_CHAN_RECV
                                        ? "rt_chan_recv_bytes"
                                        : "rt_chan_try_recv_bytes"),
                          TID_BOOL, args, 2u, bdisp, 0);
        break;
    case BI_CHAN_CLOSE:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_chan_close"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_CHAN_IS_CLOSED:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_chan_is_closed"), TID_BOOL,
                          args, 1u, bdisp, 0);
        break;
    case BI_MUTEX_CREATE:
        if (h == (TypeId)TID_MUTEX) {
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_mutex_create"), TID_U64,
                              NULL, 0u, bdisp, 0);
        } else {
            TypeLayout tl;
            if (!layout_type(mod, t, &tl)) {
                nc_set_err(c, "invalid mutex payload layout");
                return;
            }
            args[0] = cv_imm(tl.size, TID_U64);
            args[1] = cv_addr((int32_t)fc->stack_disp[base], 0);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_mutex_create_payload"), TID_U64,
                              args, 2u, bdisp, 0);
        }
        break;
    case BI_MUTEX_LOCK:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_mutex_lock"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_MUTEX_UNLOCK:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_mutex_unlock"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_MUTEX_GET:
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_mutex_get"), TID_VOID,
                          args, 2u, UINT32_MAX, 0);
        break;
    case BI_MUTEX_SWAP:
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_addr((int32_t)fc->stack_disp[base + 1u], 0);
        args[2] = cv_addr((int32_t)fc->stack_disp[base], 0);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_mutex_swap"), TID_VOID,
                          args, 3u, UINT32_MAX, 0);
        break;
    case BI_ATOMIC_CREATE: {
        unsigned width = atomic_width_of(mod, t);
        TypeId st = scalar_arg_type(t);
        if (width == 0u || st == TID_INVALID) {
            nc_set_err(c, "invalid atomic payload type");
            return;
        }
        args[0] = cv_slot(fc, base, st);
        args[1] = cv_imm(width, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_create_typed"), TID_U64,
                          args, 2u, bdisp, 0);
        break;
    }
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_LOAD_ORD: {
        unsigned width = atomic_width_of(mod, t);
        int order = bid == BI_ATOMIC_LOAD ? 4 : (int)aux;
        if (width == 0u) {
            nc_set_err(c, "invalid atomic payload type");
            return;
        }
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_imm((uint64_t)order, TID_I32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_load_ord"), TID_U64,
                          args, 2u, fc->tmp_disp, (int32_t)TMP_QWORD0);
        emit_assign_bits(c, bdisp, 0, t, fc->tmp_disp,
                         (int32_t)TMP_QWORD0);
        break;
    }
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_STORE_ORD: {
        unsigned width = atomic_width_of(mod, t);
        TypeId st = scalar_arg_type(t);
        int order = bid == BI_ATOMIC_STORE ? 4 : (int)aux;
        if (width == 0u || st == TID_INVALID) {
            nc_set_err(c, "invalid atomic payload type");
            return;
        }
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, st);
        args[2] = cv_imm((uint64_t)order, TID_I32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_store_ord"), TID_VOID,
                          args, 3u, UINT32_MAX, 0);
        break;
    }
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_ADD_ORD: {
        unsigned width = atomic_width_of(mod, t);
        TypeId st = scalar_arg_type(t);
        int order = bid == BI_ATOMIC_ADD ? 4 : (int)aux;
        if (width == 0u || st == TID_INVALID) {
            nc_set_err(c, "invalid atomic payload type");
            return;
        }
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, st);
        args[2] = cv_imm((uint64_t)order, TID_I32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_add_ord"), TID_U64,
                          args, 3u, fc->tmp_disp, (int32_t)TMP_QWORD0);
        emit_assign_bits(c, bdisp, 0, t, fc->tmp_disp,
                         (int32_t)TMP_QWORD0);
        break;
    }
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_CAS_ORD: {
        unsigned width = atomic_width_of(mod, t);
        TypeId st = scalar_arg_type(t);
        int order = bid == BI_ATOMIC_CAS ? 4 : (int)aux;
        if (width == 0u || st == TID_INVALID) {
            nc_set_err(c, "invalid atomic payload type");
            return;
        }
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, st);
        args[2] = cv_slot(fc, base + 2u, st);
        args[3] = cv_imm((uint64_t)order, TID_I32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_cas_ord"), TID_U64,
                          args, 4u, fc->tmp_disp, (int32_t)TMP_QWORD0);
        emit_assign_bits(c, bdisp, 0, t, fc->tmp_disp,
                         (int32_t)TMP_QWORD0);
        break;
    }
    case BI_ATOMIC_FENCE_ORD:
        args[0] = cv_imm((uint64_t)aux, TID_I32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_fence_ord"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_ATOMIC_WAIT: {
        unsigned width = atomic_width_of(mod, t);
        TypeId st = scalar_arg_type(t);
        if (width == 0u || st == TID_INVALID) {
            nc_set_err(c, "invalid atomic payload type");
            return;
        }
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, st);
        args[2] = cv_slot(fc, base + 2u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_atomic_wait"), TID_BOOL,
                          args, 3u, bdisp, 0);
        break;
    }
    case BI_ATOMIC_WAKE_ONE:
    case BI_ATOMIC_WAKE_ALL:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, bid == BI_ATOMIC_WAKE_ONE
                                        ? "rt_atomic_wake_one"
                                        : "rt_atomic_wake_all"),
                          TID_VOID, args, 1u, UINT32_MAX, 0);
        break;
    case BI_JOIN:
    case BI_AWAIT:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_join"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_DETACH:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_detach"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_TASK_CANCEL:
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(bdisp, 0));
        x64_mov_rm(&c->a, true, XRAX, XRAX, 0);
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0), XRAX);
        args[0] = cv_mem((int32_t)fc->tmp_disp, (int32_t)TMP_QWORD0,
                         TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_task_cancel"), TID_BOOL,
                          args, 1u, bdisp, 0);
        break;
    case BI_TASK_CANCELLED:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_task_cancelled"), TID_BOOL,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_TASK_SLEEP_MS:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_task_sleep_ms"), TID_BOOL,
                          args, 1u, bdisp, 0);
        break;
    case BI_TASK_SET_WORKERS:
        args[0] = cv_slot(fc, base, TID_I32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_task_set_workers"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_THREAD_YIELD:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_yield"), TID_VOID,
                          NULL, 0u, UINT32_MAX, 0);
        break;
    case BI_CLOCK_NOW_MS:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_clock_now_ms"), TID_I64,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_TIMER_AFTER:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_timer_after"), TID_I64,
                          args, 1u, bdisp, 0);
        break;
    case BI_TIMER_EXPIRED:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_timer_expired"), TID_BOOL,
                          args, 1u, bdisp, 0);
        break;
    case BI_TIMER_REMAINING_MS:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_timer_remaining_ms"), TID_I64,
                          args, 1u, bdisp, 0);
        break;
    case BI_TIMER_WAIT:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_timer_wait"), TID_BOOL,
                          args, 1u, bdisp, 0);
        break;
    case BI_TASK_AWAIT_TIMEOUT:
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(bdisp, 0));
        x64_mov_rm(&c->a, true, XRAX, XRAX, 0);
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0), XRAX);
        args[0] = cv_mem((int32_t)fc->tmp_disp, (int32_t)TMP_QWORD0,
                         TID_U64);
        args[1] = cv_slot(fc, base + 1u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_task_await_timeout"), TID_BOOL,
                          args, 2u, bdisp, 0);
        break;
    case BI_RAW_ALLOC:
        args[0] = cv_slot(fc, base, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_raw_alloc"), h,
                          args, 1u, bdisp, 0);
        break;
    case BI_RAW_FREE:
        args[0] = cv_slot(fc, base, h);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_raw_free"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_PTR_ADDR:
        args[0] = cv_slot(fc, base, h);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_ptr_addr"), TID_U64,
                          args, 1u, bdisp, 0);
        break;
    case BI_PTR_FROM_ADDR:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_ptr_from_addr"), h,
                          args, 1u, bdisp, 0);
        break;
    case BI_PTR_ATOMIC_LOAD:
        args[0] = cv_slot(fc, base, h);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_ptr_atomic_load"), TID_I64,
                          args, 1u, bdisp, 0);
        break;
    case BI_PTR_ATOMIC_STORE:
        args[0] = cv_slot(fc, base, h);
        args[1] = cv_slot(fc, base + 1u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_ptr_atomic_store"), TID_VOID,
                          args, 2u, UINT32_MAX, 0);
        break;
    case BI_PTR_ATOMIC_CAS:
        args[0] = cv_slot(fc, base, h);
        args[1] = cv_slot(fc, base + 1u, TID_I64);
        args[2] = cv_slot(fc, base + 2u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_ptr_atomic_cas"), TID_I64,
                          args, 3u, bdisp, 0);
        break;
    case BI_PTR_ATOMIC_ADD:
        args[0] = cv_slot(fc, base, h);
        args[1] = cv_slot(fc, base + 1u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_ptr_atomic_add"), TID_I64,
                          args, 2u, bdisp, 0);
        break;
    case BI_THREAD_ALLOC_SETUP:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_allocator_enable"), TID_VOID,
                          NULL, 0u, UINT32_MAX, 0);
        break;
    case BI_THREAD_ALLOC_RESET:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_allocator_reset"), TID_VOID,
                          NULL, 0u, UINT32_MAX, 0);
        break;
    case BI_THREAD_ALLOC_ACTIVE:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_allocator_active"), TID_BOOL,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_THREAD_ALLOC_COUNT:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_alloc_count"), TID_I64,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_THREAD_ALLOC_BYTES:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_thread_alloc_bytes"), TID_I64,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_STR_LEN:
        x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(bdisp, 8));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XRAX);
        break;
    case BI_SLICE_LEN:
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(bdisp, 8));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XRAX);
        break;
    case BI_STR_BYTE:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_slot(fc, base + 1u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_str_byte"), TID_I32,
                          args, 3u, bdisp, 0);
        break;
    case BI_STR_SLICE:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_slot(fc, base + 1u, TID_I64);
        args[3] = cv_slot(fc, base + 2u, TID_I64);
        args[4] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_PTR);
        args[5] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_LEN);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_str_slice"), TID_VOID,
                          args, 6u, UINT32_MAX, 0);
        emit_str_result_to_slot(c, fc, base);
        break;
    case BI_STR_CONCAT:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_slot_off(fc, base + 1u, 0, TID_U64);
        args[3] = cv_slot_off(fc, base + 1u, 8, TID_U32);
        args[4] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_PTR);
        args[5] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_LEN);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_str_concat"), TID_VOID,
                          args, 6u, UINT32_MAX, 0);
        emit_str_result_to_slot(c, fc, base);
        break;
    case BI_STR_EQ:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_slot_off(fc, base + 1u, 0, TID_U64);
        args[3] = cv_slot_off(fc, base + 1u, 8, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_str_eq"), TID_BOOL,
                          args, 4u, bdisp, 0);
        break;
    case BI_ASSERT:
        args[0] = cv_slot(fc, base, TID_BOOL);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_assert"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    case BI_BUF_NEW:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_buf_new"), TID_U64,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_BUF_RESERVE:
        args[0] = cv_slot(fc, base, TID_U64);
        args[1] = cv_slot(fc, base + 1u, TID_I64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_buf_reserve"), TID_VOID,
                          args, 2u, UINT32_MAX, 0);
        break;
    case BI_BUF_FREE:
        args[0] = cv_slot(fc, base, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_buf_free"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        x64_mov_m64_ri32(&c->a, XRBP, mem_disp(bdisp, 0), 0);
        break;
    case BI_SLOT_LOAD:
    case BI_SLOT_STORE:
    case BI_SLOT_GET_OPT:
    case BI_SLOT_TRY_PUSH:
        nc_set_err(c, "slot intrinsics must be lowered before native codegen");
        break;
    case BI_EPRINT_STR:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_write_stderr"), TID_VOID,
                          args, 2u, UINT32_MAX, 0);
        break;
    case BI_EPRINT_NL:
        args[0] = cv_sym(c->nl_sym);
        args[1] = cv_imm(1u, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_write_stderr"), TID_VOID,
                          args, 2u, UINT32_MAX, 0);
        break;
    case BI_FS_READ_FILE: {
        uint32_t skip = x64_new_label(&c->a);
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_PTR);
        args[3] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_LEN);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_fs_read_file"), TID_BOOL,
                          args, 4u, bdisp, 0);
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(bdisp, 0));
        x64_test_rr(&c->a, false, XRAX, XRAX);
        x64_jcc_label(&c->a, XCC_JE, skip);
        x64_mov_rm(&c->a, true, XR10, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        x64_mov_rm(&c->a, true, XRAX, XRBP,
                   mem_disp(fc->tmp_disp, (int32_t)TMP_STR_PTR));
        x64_mov_mr(&c->a, true, XR10, 0, XRAX);
        x64_mov_rm(&c->a, false, XRAX, XRBP,
                   mem_disp(fc->tmp_disp, (int32_t)TMP_STR_LEN));
        x64_mov_mr(&c->a, false, XR10, 8, XRAX);
        x64_bind_label(&c->a, skip);
        break;
    }
    case BI_FS_WRITE_FILE:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_slot_off(fc, base + 1u, 0, TID_U64);
        args[3] = cv_slot_off(fc, base + 1u, 8, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_fs_write_file"), TID_BOOL,
                          args, 4u, bdisp, 0);
        break;
    case BI_FS_EXISTS:
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_fs_exists"), TID_BOOL,
                          args, 2u, bdisp, 0);
        break;
    case BI_ARG_COUNT:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_arg_count"), TID_I32,
                          NULL, 0u, bdisp, 0);
        break;
    case BI_ARG_AT:
        args[0] = cv_slot(fc, base, TID_I32);
        args[1] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_PTR);
        args[2] = cv_addr((int32_t)fc->tmp_disp, (int32_t)TMP_STR_LEN);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_arg_at"), TID_VOID,
                          args, 3u, UINT32_MAX, 0);
        emit_str_result_to_slot(c, fc, base);
        break;
    case BI_COUNT:
    default:
        nc_set_err(c, "unknown builtin in native backend");
        break;
    }
}

static void emit_index_bounds_imm(NCtx *c, XReg idx, uint32_t len) {
    uint32_t nonneg = x64_new_label(&c->a);
    x64_test_rr(&c->a, true, idx, idx);
    x64_jcc_label(&c->a, XCC_JGE, nonneg);
    emit_trap(c, (uint32_t)RT_TRAP_R0010);
    x64_bind_label(&c->a, nonneg);
    x64_cmp_ri32(&c->a, true, idx, (int32_t)len);
    emit_cond_trap(c, XCC_JB, (uint32_t)RT_TRAP_R0010);
}

static uint32_t spawn_args_layout(const BcModule *mod, const BcFunction *fn,
                                  uint32_t *offsets) {
    uint32_t off = 0;
    uint32_t maxa = 1;
    uint32_t k;
    for (k = 0; k < fn->nparams; k++) {
        TypeLayout tl;
        if (!layout_type(mod, fn->local_types[k], &tl)) {
            return 0;
        }
        off = align_up_u32(off, tl.align);
        offsets[k] = off;
        off += tl.size;
        if (tl.align > maxa) {
            maxa = tl.align;
        }
    }
    off = align_up_u32(off, maxa);
    return off == 0 ? 1u : off;
}

static bool closure_env_layout(const BcModule *mod, const BcFunction *target,
                               uint32_t nexp, uint32_t ncap,
                               uint32_t *offs, uint32_t *out_size,
                               uint32_t *out_align) {
    uint32_t off = 0;
    uint32_t maxa = 1;
    uint32_t j;
    for (j = 0; j < ncap; j++) {
        TypeLayout tl;
        if (nexp + j >= target->local_count ||
            !layout_type(mod, target->local_types[nexp + j], &tl)) {
            return false;
        }
        off = align_up_u32(off, tl.align == 0 ? 1u : tl.align);
        if (offs != NULL) {
            offs[j] = off;
        }
        off += tl.size;
        if (tl.align > maxa) {
            maxa = tl.align;
        }
    }
    off = align_up_u32(off, maxa);
    if (off == 0) {
        off = 1;
    }
    *out_size = off;
    *out_align = maxa;
    return true;
}

static void emit_throw_op(FnCode *fc, const BcInstr *ins, int32_t d) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    TypeId et = (TypeId)ins->operand;
    uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
    uint32_t poff0 = 0;
    uint32_t poff1 = 0;
    uint32_t else_lab;
    uint32_t done_lab;
    CallVal args[3];
    if (!enum_payload_offset(mod, et, 0, &poff0) ||
        !enum_payload_offset(mod, et, 1, &poff1)) {
        nc_set_err(c, "invalid exception enum type");
        return;
    }
    x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(sdisp, 0));
    x64_cmp_ri32(&c->a, false, XRAX, 0);
    else_lab = x64_new_label(&c->a);
    done_lab = x64_new_label(&c->a);
    x64_jcc_label(&c->a, XCC_JNE, else_lab);
    args[0] = cv_imm(0u, TID_U32);
    args[1] = cv_slot_off(fc, (uint32_t)(d - 1), (int32_t)poff0, TID_U64);
    args[2] = cv_slot_off(fc, (uint32_t)(d - 1), (int32_t)(poff0 + 8u),
                          TID_U32);
    emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_exc_throw_str"),
                      TID_VOID, args, 3u, UINT32_MAX, 0);
    x64_jmp_label(&c->a, done_lab);
    x64_bind_label(&c->a, else_lab);
    args[0] = cv_slot_off(fc, (uint32_t)(d - 1), 0, TID_U32);
    args[1] = cv_slot_off(fc, (uint32_t)(d - 1), (int32_t)poff1, TID_I64);
    emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_exc_throw_i64"),
                      TID_VOID, args, 2u, UINT32_MAX, 0);
    x64_bind_label(&c->a, done_lab);
}

static void emit_exc_take_op(FnCode *fc, const BcInstr *ins) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    uint32_t lslot = ins->operand;
    TypeId ety = (TypeId)ins->imm;
    uint32_t ldisp;
    uint32_t poff0 = 0;
    uint32_t poff1 = 0;
    uint32_t else_lab;
    uint32_t done_lab;
    if (lslot >= fc->fn->local_count ||
        !enum_payload_offset(mod, ety, 0, &poff0) ||
        !enum_payload_offset(mod, ety, 1, &poff1)) {
        nc_set_err(c, "invalid exception take");
        return;
    }
    ldisp = fc->local_disp[lslot];
    x64_lea(&c->a, XRDI, XRBP, mem_disp(fc->sret_temp_disp, 0));
    x64_call_sym(&c->a, rt_sym(c, "rt_exc_take"));
    /* tag at temp+0 */
    x64_mov_rm(&c->a, false, XRAX, XRBP,
               mem_disp(fc->sret_temp_disp, 0));
    x64_mov_mr(&c->a, false, XRBP, mem_disp(ldisp, 0), XRAX);
    x64_test_rr(&c->a, false, XRAX, XRAX);
    else_lab = x64_new_label(&c->a);
    done_lab = x64_new_label(&c->a);
    x64_jcc_label(&c->a, XCC_JNE, else_lab);
    /* variant 0: str at temp+8 (ptr), temp+16 (len u32) */
    x64_mov_rm(&c->a, true, XRAX, XRBP,
               mem_disp(fc->sret_temp_disp, 8));
    x64_mov_mr(&c->a, true, XRBP,
               mem_disp(ldisp, (int32_t)poff0), XRAX);
    x64_mov_rm(&c->a, false, XRAX, XRBP,
               mem_disp(fc->sret_temp_disp, 16));
    x64_mov_mr(&c->a, false, XRBP,
               mem_disp(ldisp, (int32_t)(poff0 + 8u)), XRAX);
    x64_jmp_label(&c->a, done_lab);
    x64_bind_label(&c->a, else_lab);
    x64_mov_rm(&c->a, true, XRAX, XRBP,
               mem_disp(fc->sret_temp_disp, 24));
    x64_mov_mr(&c->a, true, XRBP,
               mem_disp(ldisp, (int32_t)poff1), XRAX);
    x64_bind_label(&c->a, done_lab);
}

static void emit_copy_slot_base_to_offset(NCtx *c, uint32_t slot_disp,
                                          int32_t dst_off, uint32_t size) {
    if (size == 0 || dst_off == 0) {
        return;
    }
    if ((uint32_t)dst_off >= size) {
        emit_copy_fixed(c, XRBP, mem_disp(slot_disp, dst_off),
                        XRBP, mem_disp(slot_disp, 0), size);
        return;
    }
    /* dst > src and overlapping: copy backward with DF=1. */
    x64_lea(&c->a, XRDI, XRBP,
            mem_disp(slot_disp, dst_off + (int32_t)size - 1));
    x64_lea(&c->a, XRSI, XRBP,
            mem_disp(slot_disp, (int32_t)size - 1));
    x64_mov_ri32(&c->a, XRCX, size);
    x64_std(&c->a);
    x64_rep_movsb(&c->a);
    x64_cld(&c->a);
}

static uint32_t extern_func_sym(NCtx *c, uint32_t func_idx) {
    const BcFunction *fn;
    char name[260];
    if (c->func_syms[func_idx] != UINT32_MAX) {
        return c->func_syms[func_idx];
    }
    fn = &c->mod->funcs[func_idx];
    if (fn->name_len >= sizeof(name)) {
        nc_set_err(c, "function name too long");
        return 0;
    }
    memcpy(name, fn->name, fn->name_len);
    name[fn->name_len] = '\0';
    c->func_syms[func_idx] = x64_undef_sym(&c->a, name);
    return c->func_syms[func_idx];
}

static void emit_instr(FnCode *fc, uint32_t pc, const BcInstr *ins,
                       int32_t d) {
    NCtx *c = fc->c;
    const BcModule *mod = c->mod;
    BcOp op = (BcOp)ins->op;
    switch (op) {
    case BC_NOP:
        break;
    case BC_PUSH_I32:
    case BC_PUSH_U32:
        x64_mov_m32_ri32(&c->a, XRBP, mem_disp(fc->stack_disp[(uint32_t)d], 0),
                         (uint32_t)ins->imm);
        break;
    case BC_PUSH_I64:
    case BC_PUSH_U64:
        x64_mov_ri64(&c->a, XRAX, ins->imm);
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->stack_disp[(uint32_t)d], 0), XRAX);
        break;
    case BC_PUSH_F32:
        x64_mov_m32_ri32(&c->a, XRBP, mem_disp(fc->stack_disp[(uint32_t)d], 0),
                         (uint32_t)ins->imm);
        break;
    case BC_PUSH_F64:
        x64_mov_ri64(&c->a, XRAX, ins->imm);
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->stack_disp[(uint32_t)d], 0), XRAX);
        break;
    case BC_PUSH_BOOL:
        x64_mov_m8_ri8(&c->a, XRBP,
                       mem_disp(fc->stack_disp[(uint32_t)d], 0),
                       ins->imm != 0 ? 1u : 0u);
        break;
    case BC_PUSH_STR: {
        uint32_t slot = (uint32_t)d;
        uint32_t sdisp = fc->stack_disp[slot];
        if (ins->operand >= mod->nstrings) {
            nc_set_err(c, "invalid string operand");
            return;
        }
        x64_lea_sym(&c->a, XRAX, c->str_syms[ins->operand]);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
        x64_mov_m32_ri32(&c->a, XRBP, mem_disp(sdisp, 8),
                         mod->strings[ins->operand].len);
        break;
    }
    case BC_LOAD: {
        TypeId lt = fc->fn->local_types[ins->operand];
        emit_copy_value(c, fc->stack_disp[(uint32_t)d], 0,
                        fc->local_disp[ins->operand], 0, lt);
        break;
    }
    case BC_STORE: {
        TypeId lt = fc->fn->local_types[ins->operand];
        emit_copy_value(c, fc->local_disp[ins->operand], 0,
                        fc->stack_disp[(uint32_t)(d - 1)], 0, lt);
        break;
    }
    case BC_POP:
        break;
    case BC_GLOBAL_LOAD: {
        const BcGlobal *g = &mod->globals[ins->operand];
        TypeKind gk = (TypeKind)mod->types[g->type].kind;
        uint32_t gdisp = fc->stack_disp[(uint32_t)d];
        if ((g->flags & BC_GLOBAL_TLS) != 0) {
            TypeLayout tl;
            if (!layout_type(mod, g->type, &tl)) {
                nc_set_err(c, "invalid thread-local global layout");
                return;
            }
            x64_tls_addr(&c->a, XR10, c->global_syms[ins->operand]);
            emit_copy_fixed(c, XRBP, mem_disp(gdisp, 0), XR10, 0, tl.size);
        } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
            if (gk == TY_F32 || gk == TY_F64) {
                CallVal args[1];
                args[0] = cv_sym(c->global_syms[ins->operand]);
                emit_call_generic(c, fc->out_area, true,
                                  rt_sym(c, gk == TY_F32
                                                ? "rt_atomic_load_f32"
                                                : "rt_atomic_load_f64"),
                                  g->type, args, 1u, gdisp, 0);
            } else {
                x64_lea_sym(&c->a, XR10, c->global_syms[ins->operand]);
                if (gk == TY_BOOL) {
                    x64_movzx_r32_m8(&c->a, XRAX, XR10, 0);
                    x64_mov_m8_r8(&c->a, XRBP, mem_disp(gdisp, 0), XRAX);
                } else if (gk == TY_I32 || gk == TY_U32) {
                    x64_mov_rm(&c->a, false, XRAX, XR10, 0);
                    x64_mov_mr(&c->a, false, XRBP, mem_disp(gdisp, 0), XRAX);
                } else if (gk == TY_I64 || gk == TY_U64) {
                    x64_mov_rm(&c->a, true, XRAX, XR10, 0);
                    x64_mov_mr(&c->a, true, XRBP, mem_disp(gdisp, 0), XRAX);
                } else {
                    nc_set_err(c, "invalid atomic global type");
                }
            }
        } else {
            TypeLayout tl;
            if (!layout_type(mod, g->type, &tl)) {
                nc_set_err(c, "invalid global type layout");
                return;
            }
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_global_lock"), TID_VOID,
                              NULL, 0u, UINT32_MAX, 0);
            x64_lea_sym(&c->a, XR10, c->global_syms[ins->operand]);
            emit_copy_fixed(c, XRBP, mem_disp(gdisp, 0), XR10, 0, tl.size);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_global_unlock"), TID_VOID,
                              NULL, 0u, UINT32_MAX, 0);
        }
        break;
    }
    case BC_GLOBAL_STORE: {
        const BcGlobal *g = &mod->globals[ins->operand];
        TypeKind gk = (TypeKind)mod->types[g->type].kind;
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        if ((g->flags & BC_GLOBAL_TLS) != 0) {
            TypeLayout tl;
            if (!layout_type(mod, g->type, &tl)) {
                nc_set_err(c, "invalid thread-local global layout");
                return;
            }
            x64_tls_addr(&c->a, XR10, c->global_syms[ins->operand]);
            emit_copy_fixed(c, XR10, 0, XRBP, mem_disp(sdisp, 0), tl.size);
        } else if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
            if (gk == TY_F32 || gk == TY_F64) {
                CallVal args[2];
                args[0] = cv_sym(c->global_syms[ins->operand]);
                args[1] = cv_slot(fc, (uint32_t)(d - 1), g->type);
                emit_call_generic(c, fc->out_area, true,
                                  rt_sym(c, gk == TY_F32
                                                ? "rt_atomic_store_f32"
                                                : "rt_atomic_store_f64"),
                                  TID_VOID, args, 2u, UINT32_MAX, 0);
            } else {
                x64_lea_sym(&c->a, XR10, c->global_syms[ins->operand]);
                if (gk == TY_BOOL) {
                    x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(sdisp, 0));
                    x64_mov_m8_r8(&c->a, XR10, 0, XRAX);
                } else if (gk == TY_I32 || gk == TY_U32) {
                    x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(sdisp, 0));
                    x64_mov_mr(&c->a, false, XR10, 0, XRAX);
                } else if (gk == TY_I64 || gk == TY_U64) {
                    x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(sdisp, 0));
                    x64_mov_mr(&c->a, true, XR10, 0, XRAX);
                } else {
                    nc_set_err(c, "invalid atomic global type");
                    return;
                }
                x64_mfence(&c->a);
            }
        } else {
            TypeLayout tl;
            if (!layout_type(mod, g->type, &tl)) {
                nc_set_err(c, "invalid global type layout");
                return;
            }
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_global_lock"), TID_VOID,
                              NULL, 0u, UINT32_MAX, 0);
            x64_lea_sym(&c->a, XR10, c->global_syms[ins->operand]);
            emit_copy_fixed(c, XR10, 0, XRBP, mem_disp(sdisp, 0), tl.size);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_global_unlock"), TID_VOID,
                              NULL, 0u, UINT32_MAX, 0);
        }
        break;
    }
    case BC_MAKE_GLOBAL_REF: {
        uint32_t slot = (uint32_t)d;
        if (ins->operand >= mod->nglobals) {
            nc_set_err(c, "invalid global reference");
            return;
        }
        if ((mod->globals[ins->operand].flags & BC_GLOBAL_TLS) != 0) {
            x64_tls_addr(&c->a, XRAX, c->global_syms[ins->operand]);
        } else {
            x64_lea_sym(&c->a, XRAX, c->global_syms[ins->operand]);
        }
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->stack_disp[slot], 0), XRAX);
        break;
    }
    case BC_NEG_I32:
        emit_neg_int(c, false, (ins->operand & BC_OPF_NOCHECK) != 0,
                     fc->stack_disp[(uint32_t)(d - 1)]);
        break;
    case BC_NEG_I64:
        emit_neg_int(c, true, (ins->operand & BC_OPF_NOCHECK) != 0,
                     fc->stack_disp[(uint32_t)(d - 1)]);
        break;
    case BC_NEG_F32: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_alu_ri32(&c->a, 6u, false, XRAX, (int32_t)UINT32_C(0x80000000));
        x64_mov_mr(&c->a, false, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_NEG_F64: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_mov_ri64(&c->a, XR10, UINT64_C(0x8000000000000000));
        x64_alu_rr(&c->a, 0x31u, true, XRAX, XR10);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_NOT_BOOL: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_alu_ri32(&c->a, 6u, false, XRAX, 1);
        x64_mov_m8_r8(&c->a, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_BITNOT_I32:
    case BC_BITNOT_U32: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_not(&c->a, false, XRAX);
        x64_mov_mr(&c->a, false, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_BITNOT_I64:
    case BC_BITNOT_U64: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_not(&c->a, true, XRAX);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_EQ_BOOL:
    case BC_NE_BOOL: {
        uint32_t ldisp = fc->stack_disp[(uint32_t)(d - 2)];
        uint32_t rdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(ldisp, 0));
        x64_movzx_r32_m8(&c->a, XRCX, XRBP, mem_disp(rdisp, 0));
        x64_cmp_rr(&c->a, false, XRAX, XRCX);
        emit_bool_store_from_flags(c, op == BC_EQ_BOOL ? XCC_JE : XCC_JNE,
                                   ldisp);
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
    case BC_GT_U64: case BC_GE_U64:
    case BC_AND_I32: case BC_OR_I32: case BC_XOR_I32:
    case BC_AND_I64: case BC_OR_I64: case BC_XOR_I64:
    case BC_AND_U32: case BC_OR_U32: case BC_XOR_U32:
    case BC_AND_U64: case BC_OR_U64: case BC_XOR_U64:
    case BC_SHL_I32: case BC_SHL_I64:
    case BC_SHL_U32: case BC_SHL_U64:
    case BC_SHR_I32: case BC_SHR_I64:
    case BC_SHR_U32: case BC_SHR_U64:
        emit_int_binop(fc, ins, d);
        break;
    case BC_ADD_F32: case BC_SUB_F32: case BC_MUL_F32: case BC_DIV_F32:
    case BC_EQ_F32: case BC_NE_F32: case BC_LT_F32: case BC_LE_F32:
    case BC_GT_F32: case BC_GE_F32:
    case BC_ADD_F64: case BC_SUB_F64: case BC_MUL_F64: case BC_DIV_F64:
    case BC_EQ_F64: case BC_NE_F64: case BC_LT_F64: case BC_LE_F64:
    case BC_GT_F64: case BC_GE_F64:
        emit_float_binop(fc, ins, d);
        break;
    case BC_JMP:
        x64_jmp_label(&c->a, pc_label(fc, ins->operand));
        break;
    case BC_JMP_IF_FALSE:
    case BC_JMP_IF_TRUE: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_test_rr(&c->a, false, XRAX, XRAX);
        x64_jcc_label(&c->a, op == BC_JMP_IF_FALSE ? XCC_JE : XCC_JNE,
                      pc_label(fc, ins->operand));
        break;
    }
    case BC_CALL: {
        const BcFunction *callee = &mod->funcs[ins->operand];
        uint32_t base = (uint32_t)(d - (int32_t)callee->nparams);
        CallVal *args = NULL;
        uint32_t k;
        bool use_sym = false;
        uint32_t target = 0;
        uint32_t dest = UINT32_MAX;
        if (callee->nparams > 0) {
            args = (CallVal *)calloc(callee->nparams, sizeof(CallVal));
            if (args == NULL) {
                nc_set_err(c, "out of memory lowering native call");
                return;
            }
            for (k = 0; k < callee->nparams; k++) {
                args[k] = cv_slot(fc, base + k, callee->local_types[k]);
            }
        }
        if ((callee->flags & BC_FUNC_EXTERN) != 0) {
            use_sym = true;
            target = extern_func_sym(c, ins->operand);
        } else {
            target = c->func_labels[ins->operand];
        }
        if (callee->ret_type != TID_VOID) {
            dest = fc->stack_disp[base];
        }
        emit_call_generic(c, fc->out_area, use_sym, target,
                          callee->ret_type, args, callee->nparams, dest, 0);
        free(args);
        break;
    }
    case BC_CALL_BUILTIN:
        emit_builtin_call(fc, ins, d);
        break;
    case BC_PUSH_FN: {
        uint32_t target = ins->operand;
        TypeId ft = (TypeId)ins->imm;
        uint32_t slot = (uint32_t)d;
        uint32_t sdisp = fc->stack_disp[slot];
        if (target >= mod->nfuncs || (size_t)ft >= mod->ntypes ||
            mod->types[ft].kind != (uint32_t)TY_FN_PTR) {
            nc_set_err(c, "invalid function reference");
            return;
        }
        if ((mod->funcs[target].flags & BC_FUNC_EXTERN) != 0) {
            x64_lea_sym(&c->a, XRAX, extern_func_sym(c, target));
        } else {
            x64_lea_label(&c->a, XRAX, c->func_labels[target]);
        }
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_CALL_INDIRECT: {
        TypeId ft = (TypeId)ins->operand;
        const BcTypeDef *ftd;
        uint32_t np;
        uint32_t base;
        uint32_t fn_disp;
        uint32_t dest;
        uint32_t k;
        uint32_t ok;
        CallVal *args = NULL;
        if ((size_t)ft >= mod->ntypes ||
            mod->types[ft].kind != (uint32_t)TY_FN_PTR) {
            nc_set_err(c, "invalid indirect call type");
            return;
        }
        ftd = &mod->types[ft];
        np = ftd->nfields;
        base = (uint32_t)(d - 1 - (int32_t)np);
        fn_disp = fc->stack_disp[base];
        x64_mov_rm(&c->a, true, XR11, XRBP, mem_disp(fn_disp, 0));
        ok = x64_new_label(&c->a);
        x64_test_rr(&c->a, true, XR11, XR11);
        x64_jcc_label(&c->a, XCC_JNE, ok);
        emit_trap(c, (uint32_t)RT_TRAP_R0014);
        x64_bind_label(&c->a, ok);
        if (np > 0) {
            args = (CallVal *)calloc(np, sizeof(CallVal));
            if (args == NULL) {
                nc_set_err(c, "out of memory lowering indirect call");
                return;
            }
            for (k = 0; k < np; k++) {
                args[k] = cv_slot(fc, base + 1u + k, ftd->field_types[k]);
            }
        }
        dest = ftd->base != (TypeId)TID_VOID ? fc->stack_disp[base]
                                             : UINT32_MAX;
        emit_call_kind(c, fc->out_area, false, 0, (TypeId)ftd->base, args,
                       np, dest, 0, true, XR11);
        free(args);
        break;
    }
    case BC_MAKE_CLOSURE: {
        uint32_t target = ins->operand;
        TypeId ft = BC_CLOSURE_IMM_TYPE(ins->imm);
        uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
        const BcTypeDef *ftd;
        const BcFunction *callee;
        uint32_t base;
        uint32_t rdisp;
        uint32_t nexp;
        uint32_t j;
        uint32_t *offs = NULL;
        uint32_t env_size = 0;
        uint32_t env_align = 1;
        if (target >= mod->nfuncs || (size_t)ft >= mod->ntypes ||
            mod->types[ft].kind != (uint32_t)TY_FN ||
            c->closure_labels[target] == UINT32_MAX) {
            nc_set_err(c, "invalid closure creation");
            return;
        }
        ftd = &mod->types[ft];
        callee = &mod->funcs[target];
        nexp = ftd->nfields;
        base = (uint32_t)(d - (int32_t)ncap);
        rdisp = fc->stack_disp[base];
        if (ncap > 0) {
            offs = (uint32_t *)calloc(ncap, sizeof(uint32_t));
            if (offs == NULL ||
                !closure_env_layout(mod, callee, nexp, ncap, offs,
                                    &env_size, &env_align)) {
                free(offs);
                nc_set_err(c, "invalid closure environment layout");
                return;
            }
            {
                CallVal alloc_args[1];
                alloc_args[0] = cv_imm(env_size, TID_U64);
                emit_call_generic(c, fc->out_area, true,
                                  rt_sym(c, "rt_box_alloc"), TID_U64,
                                  alloc_args, 1u, fc->tmp_disp,
                                  (int32_t)TMP_QWORD0);
            }
            x64_mov_rm(&c->a, true, XR10, XRBP,
                       mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0));
            for (j = 0; j < ncap; j++) {
                TypeLayout tl;
                if (!layout_type(mod, callee->local_types[nexp + j], &tl)) {
                    free(offs);
                    nc_set_err(c, "invalid closure capture layout");
                    return;
                }
                emit_copy_fixed(c, XR10, (int32_t)offs[j], XRBP,
                                mem_disp(fc->stack_disp[base + j], 0),
                                tl.size);
            }
            free(offs);
            x64_mov_mr(&c->a, true, XRBP, mem_disp(rdisp, 8), XR10);
            x64_lea_label(&c->a, XRAX, c->closure_labels[target]);
            x64_mov_mr(&c->a, true, XRBP, mem_disp(rdisp, 0), XRAX);
        } else {
            x64_lea_label(&c->a, XRAX, c->closure_labels[target]);
            x64_mov_mr(&c->a, true, XRBP, mem_disp(rdisp, 0), XRAX);
            x64_mov_m64_ri32(&c->a, XRBP, mem_disp(rdisp, 8), 0);
        }
        (void)env_align;
        break;
    }
    case BC_CALL_FN: {
        TypeId ft = (TypeId)ins->operand;
        const BcTypeDef *ftd;
        uint32_t np;
        uint32_t base;
        uint32_t fn_slot;
        uint32_t fn_disp;
        TypeId rt;
        uint32_t k;
        uint32_t ok;
        if ((size_t)ft >= mod->ntypes ||
            mod->types[ft].kind != (uint32_t)TY_FN) {
            nc_set_err(c, "invalid function call value type");
            return;
        }
        ftd = &mod->types[ft];
        np = ftd->nfields;
        rt = (TypeId)ftd->base;
        fn_slot = (uint32_t)(d - 1);
        base = (uint32_t)(d - 1 - (int32_t)np);
        fn_disp = fc->stack_disp[fn_slot];
        if (np > fc->cl_args_max) {
            nc_set_err(c, "closure argument area overflow");
            return;
        }
        for (k = 0; k < np; k++) {
            x64_lea(&c->a, XRAX, XRBP,
                    mem_disp(fc->stack_disp[base + k], 0));
            x64_mov_mr(&c->a, true, XRBP,
                       mem_disp(fc->cl_args_disp, (int32_t)(k * 8u)), XRAX);
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(fn_disp, 8));
        x64_mov_rm(&c->a, true, XR11, XRBP, mem_disp(fn_disp, 0));
        ok = x64_new_label(&c->a);
        x64_test_rr(&c->a, true, XR11, XR11);
        x64_jcc_label(&c->a, XCC_JNE, ok);
        emit_trap(c, (uint32_t)RT_TRAP_R0014);
        x64_bind_label(&c->a, ok);
        x64_mov_rr(&c->a, true, XRDI, XR10);
        if (np > 0) {
            x64_lea(&c->a, XRSI, XRBP,
                    mem_disp(fc->cl_args_disp, 0));
        } else {
            x64_mov_ri32(&c->a, XRSI, 0);
        }
        if (rt != TID_VOID) {
            x64_lea(&c->a, XRDX, XRBP,
                    mem_disp(fc->cl_ret_disp, 0));
        } else {
            x64_mov_ri32(&c->a, XRDX, 0);
        }
        x64_call_reg(&c->a, XR11);
        if (rt != TID_VOID) {
            emit_copy_value(c, fc->stack_disp[base], 0, fc->cl_ret_disp, 0,
                            rt);
        }
        break;
    }
    case BC_RETURN_VALUE:
        emit_return_value(fc, fc->stack_disp[(uint32_t)(d - 1)]);
        break;
    case BC_RETURN_VOID:
        emit_return_void(fc);
        break;
    case BC_TRAP_INTERNAL:
        emit_trap(c, (uint32_t)RT_TRAP_R0000);
        break;
    case BC_CONTRACT_CHECK: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        uint32_t trap;
        uint32_t ok = x64_new_label(&c->a);
        switch ((ContractKind)ins->operand) {
        case CONTRACT_REQUIRES: trap = (uint32_t)RT_TRAP_R0006; break;
        case CONTRACT_ENSURES: trap = (uint32_t)RT_TRAP_R0007; break;
        case CONTRACT_INVARIANT: trap = (uint32_t)RT_TRAP_R0008; break;
        case CONTRACT_DECREASES: trap = (uint32_t)RT_TRAP_R0009; break;
        default:
            nc_set_err(c, "invalid contract kind");
            return;
        }
        x64_movzx_r32_m8(&c->a, XRAX, XRBP, mem_disp(sdisp, 0));
        x64_test_rr(&c->a, false, XRAX, XRAX);
        x64_jcc_label(&c->a, XCC_JNE, ok);
        emit_trap(c, trap);
        x64_bind_label(&c->a, ok);
        break;
    }
    case BC_STRUCT_NEW: {
        const BcTypeDef *td = &mod->types[ins->operand];
        TypeLayout body;
        uint32_t base = (uint32_t)(d - (int32_t)td->nfields);
        uint32_t bdisp = fc->stack_disp[base];
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        uint32_t f;
        if (!layout_aggregate_body(mod, (TypeId)ins->operand, &body)) {
            nc_set_err(c, "invalid struct body layout");
            return;
        }
        if (boxed) {
            CallVal alloc_args[1];
            alloc_args[0] = cv_imm(body.size, TID_U64);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_box_alloc"), TID_U64,
                              alloc_args, 1u, fc->tmp_disp,
                              (int32_t)TMP_QWORD0);
            x64_mov_rm(&c->a, true, XR10, XRBP,
                       mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0));
            for (f = 0; f < td->nfields; f++) {
                uint32_t foff = 0;
                TypeLayout fl;
                if (!layout_struct_field(mod, (TypeId)ins->operand, f, &foff,
                                         &fl)) {
                    nc_set_err(c, "invalid struct field layout");
                    return;
                }
                emit_copy_fixed(c, XR10, (int32_t)foff, XRBP,
                                mem_disp(fc->stack_disp[base + f], 0),
                                fl.size);
            }
            x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XR10);
        } else {
            for (f = 1; f < td->nfields; f++) {
                uint32_t foff = 0;
                TypeLayout fl;
                if (!layout_struct_field(mod, (TypeId)ins->operand, f, &foff,
                                         &fl)) {
                    nc_set_err(c, "invalid struct field layout");
                    return;
                }
                emit_copy_fixed(c, XRBP, mem_disp(bdisp, (int32_t)foff),
                                XRBP,
                                mem_disp(fc->stack_disp[base + f], 0),
                                fl.size);
            }
        }
        break;
    }
    case BC_ENUM_NEW: {
        const BcTypeDef *td = &mod->types[ins->operand];
        uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
        uint32_t nargs = (uint32_t)(ins->imm >> 32);
        const BcVariantDef *vd;
        TypeLayout body;
        uint32_t base = (uint32_t)(d - (int32_t)nargs);
        uint32_t bdisp = fc->stack_disp[base];
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        uint32_t f;
        if (variant >= td->nvariants) {
            nc_set_err(c, "invalid enum variant");
            return;
        }
        vd = &td->variants[variant];
        if (!layout_aggregate_body(mod, (TypeId)ins->operand, &body)) {
            nc_set_err(c, "invalid enum body layout");
            return;
        }
        if (boxed) {
            CallVal alloc_args[1];
            alloc_args[0] = cv_imm(body.size, TID_U64);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_box_alloc"), TID_U64,
                              alloc_args, 1u, fc->tmp_disp,
                              (int32_t)TMP_QWORD0);
            x64_mov_rm(&c->a, true, XR10, XRBP,
                       mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0));
            x64_mov_ri32(&c->a, XRAX, variant);
            x64_mov_mr(&c->a, false, XR10, 0, XRAX);
            for (f = 0; f < nargs; f++) {
                uint32_t foff = 0;
                TypeLayout fl;
                if (!enum_field_offset(mod, (TypeId)ins->operand, variant, f,
                                       &foff, &fl)) {
                    nc_set_err(c, "invalid enum field layout");
                    return;
                }
                emit_copy_fixed(c, XR10, (int32_t)foff, XRBP,
                                mem_disp(fc->stack_disp[base + f], 0),
                                fl.size);
            }
            x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XR10);
        } else {
            for (f = 0; f < nargs; f++) {
                uint32_t foff = 0;
                TypeLayout fl;
                if (!enum_field_offset(mod, (TypeId)ins->operand, variant, f,
                                       &foff, &fl)) {
                    nc_set_err(c, "invalid enum field layout");
                    return;
                }
                if (f == 0) {
                    emit_copy_slot_base_to_offset(c, bdisp, (int32_t)foff,
                                                  fl.size);
                } else {
                    emit_copy_fixed(c, XRBP, mem_disp(bdisp, (int32_t)foff),
                                    XRBP,
                                    mem_disp(fc->stack_disp[base + f], 0),
                                    fl.size);
                }
            }
            x64_mov_ri32(&c->a, XRAX, variant);
            x64_mov_mr(&c->a, false, XRBP, mem_disp(bdisp, 0), XRAX);
            (void)vd;
        }
        break;
    }
    case BC_FIELD_GET: {
        const BcTypeDef *td = &mod->types[ins->operand];
        uint32_t foff = 0;
        TypeLayout fl;
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        if (ins->imm >= td->nfields ||
            !layout_struct_field(mod, (TypeId)ins->operand, (uint32_t)ins->imm,
                                 &foff, &fl)) {
            nc_set_err(c, "invalid field get");
            return;
        }
        if (boxed) {
            x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(sdisp, 0));
            emit_copy_fixed(c, XRBP, mem_disp(sdisp, 0), XR10,
                            (int32_t)foff, fl.size);
        } else if (foff != 0) {
            emit_copy_fixed(c, XRBP, mem_disp(sdisp, 0), XRBP,
                            mem_disp(sdisp, (int32_t)foff), fl.size);
        }
        break;
    }
    case BC_FIELD_SET: {
        uint32_t foff = 0;
        TypeLayout fl;
        uint32_t sdisp2 = fc->stack_disp[(uint32_t)(d - 2)];
        uint32_t sdisp1 = fc->stack_disp[(uint32_t)(d - 1)];
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        if (!layout_struct_field(mod, (TypeId)ins->operand, (uint32_t)ins->imm,
                                 &foff, &fl)) {
            nc_set_err(c, "invalid field set");
            return;
        }
        if (boxed) {
            x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(sdisp2, 0));
            emit_copy_fixed(c, XR10, (int32_t)foff, XRBP,
                            mem_disp(sdisp1, 0), fl.size);
        } else {
            emit_copy_fixed(c, XRBP, mem_disp(sdisp2, (int32_t)foff), XRBP,
                            mem_disp(sdisp1, 0), fl.size);
        }
        break;
    }
    case BC_FIELD_SET_LOCAL: {
        uint32_t field = (uint32_t)(ins->imm >> 32);
        uint32_t lslot = (uint32_t)(ins->imm & UINT32_MAX);
        uint32_t foff = 0;
        TypeLayout fl;
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        if (lslot >= fc->fn->local_count ||
            !layout_struct_field(mod, (TypeId)ins->operand, field, &foff,
                                 &fl)) {
            nc_set_err(c, "invalid local field set");
            return;
        }
        if (boxed) {
            x64_mov_rm(&c->a, true, XR10, XRBP,
                       mem_disp(fc->local_disp[lslot], 0));
            emit_copy_fixed(c, XR10, (int32_t)foff, XRBP,
                            mem_disp(sdisp, 0), fl.size);
        } else {
            emit_copy_fixed(c, XRBP,
                            mem_disp(fc->local_disp[lslot], (int32_t)foff),
                            XRBP, mem_disp(sdisp, 0), fl.size);
        }
        break;
    }
    case BC_FIELD_SET_REF: {
        uint32_t foff = 0;
        TypeLayout fl;
        uint32_t rdisp = fc->stack_disp[(uint32_t)(d - 2)];
        uint32_t vdisp = fc->stack_disp[(uint32_t)(d - 1)];
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        if (!layout_struct_field(mod, (TypeId)ins->operand, (uint32_t)ins->imm,
                                 &foff, &fl)) {
            nc_set_err(c, "invalid reference field set");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(rdisp, 0));
        if (boxed) {
            x64_mov_rm(&c->a, true, XR10, XR10, 0);
        }
        emit_copy_fixed(c, XR10, (int32_t)foff, XRBP,
                        mem_disp(vdisp, 0), fl.size);
        break;
    }
    case BC_ENUM_TAG: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        if (layout_type_is_recursive(mod, (TypeId)ins->operand)) {
            x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(sdisp, 0));
            x64_mov_rm(&c->a, false, XRAX, XR10, 0);
        } else {
            x64_mov_rm(&c->a, false, XRAX, XRBP, mem_disp(sdisp, 0));
        }
        x64_mov_mr(&c->a, false, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_ENUM_PAYLOAD: {
        const BcTypeDef *td = &mod->types[ins->operand];
        uint32_t variant = (uint32_t)(ins->imm & UINT32_MAX);
        uint32_t field = (uint32_t)(ins->imm >> 32);
        uint32_t poff = 0;
        TypeLayout fl;
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        TypeId pt;
        bool boxed = layout_type_is_recursive(mod, (TypeId)ins->operand);
        if (variant >= td->nvariants || field >= td->variants[variant].nfields ||
            !enum_field_offset(mod, (TypeId)ins->operand, variant, field,
                               &poff, &fl)) {
            nc_set_err(c, "invalid enum payload");
            return;
        }
        pt = td->variants[variant].field_types[field];
        (void)pt;
        if (boxed) {
            x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(sdisp, 0));
            emit_copy_fixed(c, XRBP, mem_disp(sdisp, 0), XR10,
                            (int32_t)poff, fl.size);
        } else {
            emit_copy_fixed(c, XRBP, mem_disp(sdisp, 0), XRBP,
                            mem_disp(sdisp, (int32_t)poff), fl.size);
        }
        break;
    }
    case BC_EQ_STR:
    case BC_NE_STR:
        emit_str_eq_ne(fc, ins, d);
        break;
    case BC_LT_STR:
    case BC_LE_STR:
    case BC_GT_STR:
    case BC_GE_STR:
        emit_str_cmp(fc, ins, d);
        break;
    case BC_STR_GET: {
        uint32_t base = (uint32_t)(d - 2);
        CallVal args[3];
        args[0] = cv_slot_off(fc, base, 0, TID_U64);
        args[1] = cv_slot_off(fc, base, 8, TID_U32);
        args[2] = cv_slot(fc, base + 1u, TID_I64);
        emit_call_generic(c, fc->out_area, true, rt_sym(c, "rt_str_byte"),
                          TID_I32, args, 3u, fc->stack_disp[base], 0);
        break;
    }
    case BC_STR_FROM:
        emit_str_from(fc, ins, d);
        break;
    case BC_ARRAY_NEW: {
        const BcTypeDef *td = &mod->types[ins->operand];
        uint32_t base = (uint32_t)(d - (int32_t)td->array_len);
        uint32_t bdisp = fc->stack_disp[base];
        TypeLayout el;
        uint32_t k;
        if (!layout_type(mod, td->base, &el)) {
            nc_set_err(c, "invalid array element layout");
            return;
        }
        for (k = 1; k < td->array_len; k++) {
            emit_copy_fixed(c, XRBP,
                            mem_disp(bdisp, (int32_t)(k * el.size)), XRBP,
                            mem_disp(fc->stack_disp[base + k], 0), el.size);
        }
        break;
    }
    case BC_ARRAY_GET:
    case BC_ARRAY_GET_NC: {
        const BcTypeDef *td = &mod->types[ins->operand];
        TypeLayout el;
        uint32_t base = (uint32_t)(d - 2);
        uint32_t adisp = fc->stack_disp[base];
        if (!layout_type(mod, td->base, &el)) {
            nc_set_err(c, "invalid array element layout");
            return;
        }
        x64_mov_rm(&c->a, true, XRCX, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        if (op == BC_ARRAY_GET) {
            emit_index_bounds_imm(c, XRCX, td->array_len);
        }
        x64_lea(&c->a, XR10, XRBP, mem_disp(adisp, 0));
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, el.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR10, XRAX);
        emit_copy_fixed(c, XRBP, mem_disp(adisp, 0), XR10, 0, el.size);
        break;
    }
    case BC_ARRAY_SET_LOCAL:
    case BC_ARRAY_SET_LOCAL_NC: {
        const BcTypeDef *td = &mod->types[ins->operand];
        TypeLayout el;
        uint32_t lslot = (uint32_t)ins->imm;
        uint32_t vdisp;
        if (lslot >= fc->fn->local_count ||
            !layout_type(mod, td->base, &el)) {
            nc_set_err(c, "invalid local array set");
            return;
        }
        vdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_mov_rm(&c->a, true, XRCX, XRBP,
                   mem_disp(fc->stack_disp[(uint32_t)(d - 2)], 0));
        if (op == BC_ARRAY_SET_LOCAL) {
            emit_index_bounds_imm(c, XRCX, td->array_len);
        }
        x64_lea(&c->a, XR10, XRBP,
                mem_disp(fc->local_disp[lslot], 0));
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, el.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR10, XRAX);
        emit_copy_fixed(c, XR10, 0, XRBP, mem_disp(vdisp, 0), el.size);
        break;
    }
    case BC_SLOT_LOAD: {
        TypeId st = (TypeId)ins->operand;
        TypeLayout tl;
        uint32_t base = (uint32_t)(d - 2);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t idisp = fc->stack_disp[base + 1u];
        uint32_t ok1 = x64_new_label(&c->a);
        uint32_t ok2 = x64_new_label(&c->a);
        if (!layout_type(mod, st, &tl)) {
            nc_set_err(c, "invalid slot type layout");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JNE, ok1);
        emit_trap(c, (uint32_t)RT_TRAP_R0000);
        x64_bind_label(&c->a, ok1);
        x64_mov_rm(&c->a, true, XRCX, XRBP, mem_disp(idisp, 0));
        x64_mov_rm(&c->a, true, XRAX, XR10, 8);
        x64_cmp_rr(&c->a, true, XRCX, XRAX);
        x64_jcc_label(&c->a, XCC_JB, ok2);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, ok2);
        x64_mov_rm(&c->a, true, XR11, XR10, 0);
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, tl.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR11, XRAX);
        emit_copy_fixed(c, XRBP, mem_disp(bdisp, 0), XR11, 0, tl.size);
        break;
    }
    case BC_SLOT_STORE: {
        TypeId st = (TypeId)ins->operand;
        TypeLayout tl;
        uint32_t bdisp = fc->stack_disp[(uint32_t)(d - 3)];
        uint32_t idisp = fc->stack_disp[(uint32_t)(d - 2)];
        uint32_t vdisp = fc->stack_disp[(uint32_t)(d - 1)];
        uint32_t ok1 = x64_new_label(&c->a);
        uint32_t ok2 = x64_new_label(&c->a);
        if (!layout_type(mod, st, &tl)) {
            nc_set_err(c, "invalid slot type layout");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JNE, ok1);
        emit_trap(c, (uint32_t)RT_TRAP_R0000);
        x64_bind_label(&c->a, ok1);
        x64_mov_rm(&c->a, true, XRCX, XRBP, mem_disp(idisp, 0));
        x64_mov_rm(&c->a, true, XRAX, XR10, 8);
        x64_cmp_rr(&c->a, true, XRCX, XRAX);
        x64_jcc_label(&c->a, XCC_JB, ok2);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, ok2);
        x64_mov_rm(&c->a, true, XR11, XR10, 0);
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, tl.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR11, XRAX);
        emit_copy_fixed(c, XR11, 0, XRBP, mem_disp(vdisp, 0), tl.size);
        break;
    }
    case BC_SLOT_TRY_PUSH: {
        TypeId st = (TypeId)ins->operand;
        TypeLayout tl;
        uint32_t base = (uint32_t)(d - 4);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t okptr = x64_new_label(&c->a);
        uint32_t ptrdone = x64_new_label(&c->a);
        uint32_t pos = x64_new_label(&c->a);
        uint32_t limdone = x64_new_label(&c->a);
        uint32_t can = x64_new_label(&c->a);
        uint32_t end = x64_new_label(&c->a);
        if (!layout_type(mod, st, &tl)) {
            nc_set_err(c, "invalid slot type layout");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_alu_rr(&c->a, 0x31u, false, XR8, XR8);
        x64_alu_rr(&c->a, 0x31u, true, XR11, XR11);
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JNE, okptr);
        x64_jmp_label(&c->a, ptrdone);
        x64_bind_label(&c->a, okptr);
        x64_mov_rm(&c->a, true, XR11, XR10, 0);
        x64_mov_rm(&c->a, true, XR8, XR10, 8);
        x64_bind_label(&c->a, ptrdone);
        x64_mov_rm(&c->a, true, XR9, XRBP,
                   mem_disp(fc->stack_disp[base + 2u], 0));
        x64_test_rr(&c->a, true, XR9, XR9);
        x64_jcc_label(&c->a, XCC_JG, pos);
        x64_alu_rr(&c->a, 0x31u, false, XR9, XR9);
        x64_jmp_label(&c->a, limdone);
        x64_bind_label(&c->a, pos);
        x64_cmp_rr(&c->a, true, XR9, XR8);
        x64_jcc_label(&c->a, XCC_JBE, limdone);
        x64_mov_rr(&c->a, true, XR9, XR8);
        x64_bind_label(&c->a, limdone);
        x64_mov_rm(&c->a, true, XRCX, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        x64_cmp_rr(&c->a, true, XRCX, XR9);
        x64_jcc_label(&c->a, XCC_JB, can);
        x64_mov_ri64(&c->a, XRAX, UINT64_C(0xFFFFFFFFFFFFFFFF));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XRAX);
        x64_jmp_label(&c->a, end);
        x64_bind_label(&c->a, can);
        x64_mov_rr(&c->a, true, XR9, XRCX);
        x64_alu_ri32(&c->a, 0u, true, XR9, 1);
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, tl.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR11, XRAX);
        emit_copy_fixed(c, XR11, 0, XRBP,
                        mem_disp(fc->stack_disp[base + 3u], 0), tl.size);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XR9);
        x64_bind_label(&c->a, end);
        break;
    }
    case BC_SLOT_GET_OPT: {
        TypeId st = (TypeId)ins->operand;
        TypeId opt = (TypeId)ins->imm;
        TypeLayout tl;
        TypeLayout otl;
        uint32_t foff = 0;
        TypeLayout fl;
        uint32_t base = (uint32_t)(d - 3);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t ptrlab = x64_new_label(&c->a);
        uint32_t ptrdone = x64_new_label(&c->a);
        uint32_t pos = x64_new_label(&c->a);
        uint32_t limdone = x64_new_label(&c->a);
        uint32_t some = x64_new_label(&c->a);
        uint32_t end = x64_new_label(&c->a);
        if (!layout_type(mod, st, &tl) || !layout_type(mod, opt, &otl) ||
            !enum_field_offset(mod, opt, 1u, 0u, &foff, &fl)) {
            nc_set_err(c, "invalid slot get_opt layout");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_alu_rr(&c->a, 0x31u, true, XR11, XR11);
        x64_alu_rr(&c->a, 0x31u, false, XRDX, XRDX);
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JNE, ptrlab);
        x64_jmp_label(&c->a, ptrdone);
        x64_bind_label(&c->a, ptrlab);
        x64_mov_rm(&c->a, true, XR11, XR10, 0);
        x64_mov_rm(&c->a, true, XRDX, XR10, 8);
        x64_bind_label(&c->a, ptrdone);
        x64_mov_rm(&c->a, true, XR8, XRBP,
                   mem_disp(fc->stack_disp[base + 2u], 0));
        x64_test_rr(&c->a, true, XR8, XR8);
        x64_jcc_label(&c->a, XCC_JG, pos);
        x64_alu_rr(&c->a, 0x31u, false, XR8, XR8);
        x64_jmp_label(&c->a, limdone);
        x64_bind_label(&c->a, pos);
        x64_cmp_rr(&c->a, true, XR8, XRDX);
        x64_jcc_label(&c->a, XCC_JBE, limdone);
        x64_mov_rr(&c->a, true, XR8, XRDX);
        x64_bind_label(&c->a, limdone);
        x64_mov_rm(&c->a, true, XR9, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        x64_cmp_rr(&c->a, true, XR9, XR8);
        x64_jcc_label(&c->a, XCC_JB, some);
        emit_zero_mem(c, XRBP, mem_disp(bdisp, 0), otl.size);
        x64_jmp_label(&c->a, end);
        x64_bind_label(&c->a, some);
        x64_mov_rr(&c->a, true, XRAX, XR9);
        x64_mov_ri32(&c->a, XRDX, tl.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR11, XRAX);
        emit_zero_mem(c, XRBP, mem_disp(bdisp, 0), otl.size);
        emit_copy_fixed(c, XRBP, mem_disp(bdisp, (int32_t)foff), XR11, 0,
                        tl.size);
        x64_mov_ri32(&c->a, XRAX, 1);
        x64_mov_mr(&c->a, false, XRBP, mem_disp(bdisp, 0), XRAX);
        x64_bind_label(&c->a, end);
        break;
    }
    case BC_MAKE_REF: {
        uint32_t slot = (uint32_t)d;
        if (ins->operand >= fc->fn->local_count) {
            nc_set_err(c, "invalid local reference");
            return;
        }
        x64_lea(&c->a, XRAX, XRBP,
                mem_disp(fc->local_disp[ins->operand], 0));
        x64_mov_mr(&c->a, true, XRBP,
                   mem_disp(fc->stack_disp[slot], 0), XRAX);
        break;
    }
    case BC_MAKE_SLICE: {
        uint32_t slot = (uint32_t)d;
        uint32_t sdisp = fc->stack_disp[slot];
        TypeId at;
        if (ins->imm >= fc->fn->local_count ||
            !is_slice_kind(mod, (TypeId)ins->operand)) {
            nc_set_err(c, "invalid slice creation");
            return;
        }
        at = fc->fn->local_types[ins->imm];
        if ((size_t)at >= mod->ntypes ||
            mod->types[at].kind != (uint32_t)TY_ARRAY) {
            nc_set_err(c, "invalid slice source array");
            return;
        }
        x64_lea(&c->a, XRAX, XRBP,
                mem_disp(fc->local_disp[ins->imm], 0));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
        x64_mov_ri32(&c->a, XRAX, mod->types[at].array_len);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 8), XRAX);
        break;
    }
    case BC_SLICE_NEW: {
        TypeId st = (TypeId)ins->operand;
        uint32_t count = (uint32_t)ins->imm;
        uint32_t base = (uint32_t)(d - (int32_t)count);
        uint32_t bdisp = fc->stack_disp[base];
        TypeId elem;
        TypeLayout el;
        uint32_t k;
        CallVal args[2];
        if (!is_slice_kind(mod, st)) {
            nc_set_err(c, "invalid slice literal type");
            return;
        }
        elem = mod->types[st].base;
        if (!layout_type(mod, elem, &el)) {
            nc_set_err(c, "invalid slice element layout");
            return;
        }
        args[0] = cv_imm(count, TID_U64);
        args[1] = cv_imm(el.size, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_slice_alloc"), TID_U64,
                          args, 2u, fc->tmp_disp, (int32_t)TMP_QWORD0);
        x64_mov_rm(&c->a, true, XR10, XRBP,
                   mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0));
        for (k = 0; k < count; k++) {
            emit_copy_fixed(c, XR10, (int32_t)(k * el.size), XRBP,
                            mem_disp(fc->stack_disp[base + k], 0), el.size);
        }
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XR10);
        x64_mov_ri32(&c->a, XRAX, count);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 8), XRAX);
        break;
    }
    case BC_SLICE_GET: {
        TypeId st = stack_type_before(&fc->an, pc, (uint32_t)d, d - 2);
        TypeId elem;
        TypeLayout el;
        uint32_t base = (uint32_t)(d - 2);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t nonneg = x64_new_label(&c->a);
        uint32_t inrange = x64_new_label(&c->a);
        uint32_t nonnull = x64_new_label(&c->a);
        if (st == TID_INVALID || !is_slice_kind(mod, st) ||
            !layout_type(mod, mod->types[st].base, &el)) {
            nc_set_err(c, "invalid slice get type");
            return;
        }
        elem = mod->types[st].base;
        (void)elem;
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_mov_rm(&c->a, true, XR8, XRBP, mem_disp(bdisp, 8));
        x64_mov_rm(&c->a, true, XRCX, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        x64_test_rr(&c->a, true, XRCX, XRCX);
        x64_jcc_label(&c->a, XCC_JGE, nonneg);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, nonneg);
        x64_cmp_rr(&c->a, true, XRCX, XR8);
        x64_jcc_label(&c->a, XCC_JB, inrange);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, inrange);
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JNE, nonnull);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, nonnull);
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, el.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR10, XRAX);
        emit_copy_fixed(c, XRBP, mem_disp(bdisp, 0), XR10, 0, el.size);
        break;
    }
    case BC_SLICE_SET: {
        TypeId st = stack_type_before(&fc->an, pc, (uint32_t)d, d - 3);
        TypeLayout el;
        uint32_t base = (uint32_t)(d - 3);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t nonneg = x64_new_label(&c->a);
        uint32_t inrange = x64_new_label(&c->a);
        uint32_t nonnull = x64_new_label(&c->a);
        if (st == TID_INVALID || !is_slice_kind(mod, st) ||
            mod->types[st].kind != (uint32_t)TY_SLICE_MUT ||
            !layout_type(mod, mod->types[st].base, &el)) {
            nc_set_err(c, "invalid slice set type");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_mov_rm(&c->a, true, XR8, XRBP, mem_disp(bdisp, 8));
        x64_mov_rm(&c->a, true, XRCX, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        x64_test_rr(&c->a, true, XRCX, XRCX);
        x64_jcc_label(&c->a, XCC_JGE, nonneg);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, nonneg);
        x64_cmp_rr(&c->a, true, XRCX, XR8);
        x64_jcc_label(&c->a, XCC_JB, inrange);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, inrange);
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JNE, nonnull);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, nonnull);
        x64_mov_rr(&c->a, true, XRAX, XRCX);
        x64_mov_ri32(&c->a, XRDX, el.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR10, XRAX);
        emit_copy_fixed(c, XR10, 0, XRBP,
                        mem_disp(fc->stack_disp[base + 2u], 0), el.size);
        break;
    }
    case BC_SLICE_RANGE: {
        TypeId st = stack_type_before(&fc->an, pc, (uint32_t)d, d - 3);
        TypeLayout el;
        uint32_t base = (uint32_t)(d - 3);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t nonneg = x64_new_label(&c->a);
        uint32_t order = x64_new_label(&c->a);
        uint32_t hiok = x64_new_label(&c->a);
        uint32_t ptrnull = x64_new_label(&c->a);
        uint32_t ptrdone = x64_new_label(&c->a);
        if (st == TID_INVALID || !is_slice_kind(mod, st) ||
            !layout_type(mod, mod->types[st].base, &el)) {
            nc_set_err(c, "invalid slice range type");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(bdisp, 0));
        x64_mov_rm(&c->a, true, XR8, XRBP, mem_disp(bdisp, 8));
        x64_mov_rm(&c->a, true, XR9, XRBP,
                   mem_disp(fc->stack_disp[base + 1u], 0));
        x64_mov_rm(&c->a, true, XR11, XRBP,
                   mem_disp(fc->stack_disp[base + 2u], 0));
        x64_test_rr(&c->a, true, XR9, XR9);
        x64_jcc_label(&c->a, XCC_JGE, nonneg);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, nonneg);
        x64_cmp_rr(&c->a, true, XR11, XR9);
        x64_jcc_label(&c->a, XCC_JGE, order);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, order);
        x64_cmp_rr(&c->a, true, XR11, XR8);
        x64_jcc_label(&c->a, XCC_JBE, hiok);
        emit_trap(c, (uint32_t)RT_TRAP_R0010);
        x64_bind_label(&c->a, hiok);
        x64_test_rr(&c->a, true, XR10, XR10);
        x64_jcc_label(&c->a, XCC_JE, ptrnull);
        x64_mov_rr(&c->a, true, XRAX, XR9);
        x64_mov_ri32(&c->a, XRDX, el.size);
        x64_imul_rr(&c->a, true, XRAX, XRDX);
        x64_alu_rr(&c->a, 0x01u, true, XR10, XRAX);
        x64_jmp_label(&c->a, ptrdone);
        x64_bind_label(&c->a, ptrnull);
        x64_alu_rr(&c->a, 0x31u, true, XR10, XR10);
        x64_bind_label(&c->a, ptrdone);
        x64_alu_rr(&c->a, 0x29u, true, XR11, XR9);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XR10);
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 8), XR11);
        break;
    }
    case BC_SLICE_LEN: {
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        x64_mov_rm(&c->a, true, XRAX, XRBP, mem_disp(sdisp, 8));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(sdisp, 0), XRAX);
        break;
    }
    case BC_PTR_NULL: {
        uint32_t slot = (uint32_t)d;
        x64_mov_m64_ri32(&c->a, XRBP,
                         mem_disp(fc->stack_disp[slot], 0), 0);
        break;
    }
    case BC_PTR_ADD:
    case BC_PTR_SUB: {
        TypeId pt = (TypeId)ins->operand;
        TypeLayout el;
        uint32_t base = (uint32_t)(d - 2);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t ndisp = fc->stack_disp[base + 1u];
        if (!is_ptr_kind(mod, pt) ||
            !layout_type(mod, mod->types[pt].base, &el)) {
            nc_set_err(c, "invalid pointer arithmetic type");
            return;
        }
        x64_mov_rm(&c->a, true, XRDI, XRBP, mem_disp(bdisp, 0));
        x64_mov_rm(&c->a, true, XRSI, XRBP, mem_disp(ndisp, 0));
        if (op == BC_PTR_SUB) {
            uint32_t ok = x64_new_label(&c->a);
            x64_mov_ri64(&c->a, XR10, UINT64_C(0x8000000000000000));
            x64_cmp_rr(&c->a, true, XRSI, XR10);
            x64_jcc_label(&c->a, XCC_JNE, ok);
            emit_trap(c, (uint32_t)RT_TRAP_R0002);
            x64_bind_label(&c->a, ok);
            x64_neg(&c->a, true, XRSI);
        }
        x64_mov_ri32(&c->a, XRDX, el.size);
        x64_call_sym(&c->a, rt_sym(c, "rt_ptr_add"));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XRAX);
        break;
    }
    case BC_DEREF_LOAD: {
        TypeId ref_ty = stack_type_before(&fc->an, pc, (uint32_t)d, d - 1);
        TypeId base_ty;
        TypeLayout tl;
        uint32_t sdisp = fc->stack_disp[(uint32_t)(d - 1)];
        if (ref_ty == TID_INVALID ||
            (!is_ref_kind(mod, ref_ty) && !is_ptr_kind(mod, ref_ty))) {
            nc_set_err(c, "invalid deref load type");
            return;
        }
        base_ty = mod->types[ref_ty].base;
        if (!layout_type(mod, base_ty, &tl)) {
            nc_set_err(c, "invalid deref load layout");
            return;
        }
        if (is_ptr_kind(mod, ref_ty)) {
            CallVal args[1];
            args[0] = cv_slot(fc, (uint32_t)(d - 1), TID_U64);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_ptr_check"), TID_VOID,
                              args, 1u, UINT32_MAX, 0);
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(sdisp, 0));
        emit_copy_fixed(c, XRBP, mem_disp(sdisp, 0), XR10, 0, tl.size);
        break;
    }
    case BC_DEREF_STORE: {
        TypeId ref_ty = stack_type_before(&fc->an, pc, (uint32_t)d, d - 2);
        TypeId base_ty;
        TypeLayout tl;
        uint32_t rdisp = fc->stack_disp[(uint32_t)(d - 2)];
        uint32_t vdisp = fc->stack_disp[(uint32_t)(d - 1)];
        if (ref_ty == TID_INVALID ||
            (!is_ref_kind(mod, ref_ty) && !is_ptr_kind(mod, ref_ty))) {
            nc_set_err(c, "invalid deref store type");
            return;
        }
        base_ty = mod->types[ref_ty].base;
        if (!layout_type(mod, base_ty, &tl)) {
            nc_set_err(c, "invalid deref store layout");
            return;
        }
        if (is_ptr_kind(mod, ref_ty)) {
            CallVal args[1];
            args[0] = cv_slot(fc, (uint32_t)(d - 2), TID_U64);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_ptr_check"), TID_VOID,
                              args, 1u, UINT32_MAX, 0);
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(rdisp, 0));
        emit_copy_fixed(c, XR10, 0, XRBP, mem_disp(vdisp, 0), tl.size);
        break;
    }
    case BC_CAST:
        emit_cast_at(fc, pc, ins, d);
        break;
    case BC_SPAWN: {
        const BcFunction *callee = &mod->funcs[ins->operand];
        uint32_t nargs = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
        bool is_async = (ins->imm & BC_SPAWN_ASYNC_FLAG) != 0;
        uint32_t base = (uint32_t)(d - (int32_t)nargs);
        uint32_t bdisp = fc->stack_disp[base];
        uint32_t *offs = NULL;
        uint32_t arg_size;
        CallVal alloc_args[1];
        uint32_t k;
        uint32_t tramp;
        if (nargs > callee->nparams) {
            nc_set_err(c, "invalid spawn argument count");
            return;
        }
        if (nargs > 0) {
            offs = (uint32_t *)calloc(nargs, sizeof(uint32_t));
            if (offs == NULL) {
                nc_set_err(c, "out of memory lowering spawn");
                return;
            }
        }
        arg_size = spawn_args_layout(mod, callee, offs);
        if (arg_size == 0) {
            free(offs);
            nc_set_err(c, "invalid spawn argument layout");
            return;
        }
        alloc_args[0] = cv_imm(arg_size, TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_alloc_checked"), TID_U64,
                          alloc_args, 1u, fc->tmp_disp,
                          (int32_t)TMP_QWORD0);
        x64_mov_rm(&c->a, true, XR10, XRBP,
                   mem_disp(fc->tmp_disp, (int32_t)TMP_QWORD0));
        for (k = 0; k < nargs; k++) {
            TypeLayout tl;
            if (!layout_type(mod, callee->local_types[k], &tl)) {
                free(offs);
                nc_set_err(c, "invalid spawn parameter layout");
                return;
            }
            emit_copy_fixed(c, XR10, (int32_t)offs[k], XRBP,
                            mem_disp(fc->stack_disp[base + k], 0), tl.size);
        }
        free(offs);
        tramp = get_tramp_label(c, ins->operand);
        x64_lea_label(&c->a, XRDI, tramp);
        x64_mov_rr(&c->a, true, XRSI, XR10);
        x64_call_sym(&c->a, rt_sym(c, is_async ? "rt_task_spawn"
                                               : "rt_thread_spawn"));
        x64_mov_mr(&c->a, true, XRBP, mem_disp(bdisp, 0), XRAX);
        break;
    }
    case BC_SCOPE_ENTER:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_scope_enter"), TID_VOID,
                          NULL, 0u, UINT32_MAX, 0);
        break;
    case BC_SCOPE_EXIT:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_scope_exit"), TID_VOID,
                          NULL, 0u, UINT32_MAX, 0);
        break;
    case BC_SCOPE_TRACK: {
        CallVal args[1];
        args[0] = cv_slot(fc, (uint32_t)(d - 1), TID_U64);
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_scope_track"), TID_VOID,
                          args, 1u, UINT32_MAX, 0);
        break;
    }
    case BC_SELECT_BEGIN:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_select_begin"), TID_VOID,
                          NULL, 0u, UINT32_MAX, 0);
        break;
    case BC_SELECT_ARM: {
        CallVal args[2];
        if (ins->operand == 0u) {
            args[0] = cv_slot(fc, (uint32_t)(d - 2), TID_U64);
            args[1] = cv_slot(fc, (uint32_t)(d - 1), TID_U64);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_select_add_recv"), TID_VOID,
                              args, 2u, UINT32_MAX, 0);
        } else if (ins->operand == 1u) {
            args[0] = cv_slot(fc, (uint32_t)(d - 2), TID_U64);
            args[1] = cv_addr((int32_t)fc->stack_disp[(uint32_t)(d - 1)], 0);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_select_add_send"), TID_VOID,
                              args, 2u, UINT32_MAX, 0);
        } else if (ins->operand == 2u) {
            args[0] = cv_slot(fc, (uint32_t)(d - 1), TID_U64);
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_select_add_closed"), TID_VOID,
                              args, 1u, UINT32_MAX, 0);
        } else if (ins->operand == 3u) {
            emit_call_generic(c, fc->out_area, true,
                              rt_sym(c, "rt_select_add_default"), TID_VOID,
                              NULL, 0u, UINT32_MAX, 0);
        } else {
            nc_set_err(c, "invalid select arm");
        }
        break;
    }
    case BC_SELECT_RUN:
        emit_call_generic(c, fc->out_area, true,
                          rt_sym(c, "rt_select_run"), TID_I64,
                          NULL, 0u, fc->stack_disp[(uint32_t)d], 0);
        break;
    case BC_THROW:
        emit_throw_op(fc, ins, d);
        break;
    case BC_EXC_CHECK: {
        uint32_t target = pc_label(fc, ins->operand);
        x64_call_sym(&c->a, rt_sym(c, "rt_exc_pending_any"));
        x64_alu_ri32(&c->a, 4u, false, XRAX, 0xFF);
        x64_jcc_label(&c->a, XCC_JNE, target);
        break;
    }
    case BC_EXC_TAKE:
        emit_exc_take_op(fc, ins);
        break;
    case BC_ZERO:
        emit_zero_value(c, fc->stack_disp[(uint32_t)d], 0,
                        (TypeId)ins->operand);
        break;
    default:
        nc_set_err(c, "unsupported opcode in native backend");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Function / trampoline / main wrapper emission                       */
/* ------------------------------------------------------------------ */

static void emit_function(NCtx *c, const BcFunction *fn, uint32_t fidx) {
    FnCode fc;
    size_t start;
    size_t end;
    uint32_t i;
    if (!fn_setup(c, &fc, fn, fidx)) {
        fn_clear(&fc);
        return;
    }
    start = x64_text_len(&c->a);
    x64_bind_label(&c->a, c->func_labels[fidx]);
    emit_prologue(&fc);
    emit_frame_zero(&fc);
    if (!c->failed) {
        emit_frame_enter(&fc);
    }
    for (i = 0; i < fn->code_len && !c->failed; i++) {
        const BcInstr *ins = &fn->code[i];
        int32_t d;
        if (!fc.an.reachable[i]) {
            continue;
        }
        if (fc.an.edge_target[i]) {
            x64_bind_label(&c->a, pc_label(&fc, i));
        }
        if (c->track_frames && ins->line != 0u && instr_may_trap(ins)) {
            x64_mov_ri32(&c->a, XRDI, ins->line);
            x64_mov_ri32(&c->a, XRSI, ins->col);
            x64_call_sym(&c->a, rt_sym(c, "rt_native_set_loc"));
        }
        d = fc.an.depth[i];
        if (d < 0) {
            continue;
        }
        emit_instr(&fc, i, ins, d);
    }
    if (!c->failed) {
        emit_trap(c, (uint32_t)RT_TRAP_R0000);
    }
    end = x64_text_len(&c->a);
    x64_define_func_sym(&c->a, c->func_syms[fidx], start, end - start);
    fn_clear(&fc);
}

static void emit_trampoline(NCtx *c, uint32_t target_idx) {
    const BcModule *mod = c->mod;
    const BcFunction *target = &mod->funcs[target_idx];
    uint32_t used = 0;
    uint32_t vp_disp = fn_frame_alloc(&used, 8u, 8u);
    uint32_t *param_disp = NULL;
    uint32_t *offs = NULL;
    uint32_t nparams = target->nparams;
    uint32_t k;
    TypeSig retsig;
    uint32_t ret_tmp_disp = 0;
    uint32_t arg_size;
    uint32_t out_bytes = 0;
    uint32_t out_area;
    uint32_t frame_size;
    uint32_t label;
    uint32_t sym;
    size_t start;
    size_t end;
    CallVal *args = NULL;
    uint32_t dest = UINT32_MAX;
    bool use_sym = false;
    uint32_t call_target = 0;
    char symname[64];
    param_disp = (uint32_t *)calloc(nparams == 0 ? 1u : nparams,
                                    sizeof(uint32_t));
    offs = (uint32_t *)calloc(nparams == 0 ? 1u : nparams, sizeof(uint32_t));
    if (param_disp == NULL || offs == NULL) {
        free(param_disp);
        free(offs);
        nc_set_err(c, "out of memory emitting spawn trampoline");
        return;
    }
    for (k = 0; k < nparams; k++) {
        TypeLayout tl;
        if (!layout_type(mod, target->local_types[k], &tl)) {
            free(param_disp);
            free(offs);
            nc_set_err(c, "invalid spawn parameter type");
            return;
        }
        param_disp[k] = fn_frame_alloc(&used, tl.size, tl.align);
    }
    if (!type_sig(mod, target->ret_type, &retsig)) {
        free(param_disp);
        free(offs);
        nc_set_err(c, "invalid spawn target return type");
        return;
    }
    if (retsig.memory) {
        ret_tmp_disp = fn_frame_alloc(&used, retsig.size, retsig.align);
    }
    arg_size = spawn_args_layout(mod, target, offs);
    if (arg_size == 0) {
        free(param_disp);
        free(offs);
        nc_set_err(c, "invalid spawn argument layout");
        return;
    }
    if (!call_stack_bytes_for(mod, target->ret_type, target->local_types,
                              nparams, &out_bytes)) {
        free(param_disp);
        free(offs);
        nc_set_err(c, "invalid spawn target signature");
        return;
    }
    used = align_up_u32(used, 16u);
    out_area = align_up_u32(out_bytes, 16u);
    frame_size = used + out_area;
    if ((uint64_t)frame_size > 0x7FFF0000u) {
        free(param_disp);
        free(offs);
        nc_set_err(c, "spawn trampoline frame too large");
        return;
    }
    label = c->tramp_labels[target_idx];
    snprintf(symname, sizeof(symname), "ag_spawn_trampoline_%u",
             (unsigned)target_idx);
    start = x64_text_len(&c->a);
    sym = x64_new_func_sym(&c->a, symname, XSYM_LOCAL);
    x64_bind_label(&c->a, label);
    x64_push(&c->a, XRBP);
    x64_mov_rr(&c->a, true, XRBP, XRSP);
    x64_alu_ri32(&c->a, 5u, true, XRSP, (int32_t)frame_size);
    x64_mov_mr(&c->a, true, XRBP, mem_disp(vp_disp, 0), XRDI);
    x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(vp_disp, 0));
    for (k = 0; k < nparams; k++) {
        TypeLayout tl;
        if (!layout_type(mod, target->local_types[k], &tl)) {
            break;
        }
        emit_copy_fixed(c, XRBP, mem_disp(param_disp[k], 0), XR10,
                        (int32_t)offs[k], tl.size);
    }
    if (nparams > 0) {
        args = (CallVal *)calloc(nparams, sizeof(CallVal));
        if (args == NULL) {
            free(param_disp);
            free(offs);
            nc_set_err(c, "out of memory emitting spawn call");
            return;
        }
        for (k = 0; k < nparams; k++) {
            args[k] = cv_mem((int32_t)param_disp[k], 0,
                             target->local_types[k]);
        }
    }
    if ((target->flags & BC_FUNC_EXTERN) != 0) {
        use_sym = true;
        call_target = extern_func_sym(c, target_idx);
    } else {
        call_target = c->func_labels[target_idx];
    }
    dest = retsig.memory ? ret_tmp_disp : UINT32_MAX;
    emit_call_generic(c, out_area, use_sym, call_target, target->ret_type,
                      args, nparams, dest, 0);
    free(args);
    free(param_disp);
    free(offs);
    x64_mov_rm(&c->a, true, XRDI, XRBP, mem_disp(vp_disp, 0));
    x64_call_sym(&c->a, rt_sym(c, "rt_free"));
    x64_leave(&c->a);
    x64_ret(&c->a);
    end = x64_text_len(&c->a);
    x64_define_func_sym(&c->a, sym, start, end - start);
}

static void emit_closure_invoke(NCtx *c, uint32_t target_idx) {
    const BcModule *mod = c->mod;
    const BcFunction *target = &mod->funcs[target_idx];
    TypeId ft = (TypeId)c->closure_ftype[target_idx];
    const BcTypeDef *ftd = &mod->types[ft];
    uint32_t ncap = c->closure_ncap[target_idx];
    uint32_t nexp = ftd->nfields;
    uint32_t nparams = target->nparams;
    uint32_t used = 0;
    uint32_t vp_disp;
    uint32_t args_disp;
    uint32_t retp_disp;
    uint32_t *param_disp = NULL;
    uint32_t *env_offs = NULL;
    uint32_t ret_tmp_disp = 0;
    uint32_t env_size = 0;
    uint32_t env_align = 1;
    TypeLayout rtl;
    uint32_t out_bytes = 0;
    uint32_t out_area;
    uint32_t frame_size;
    uint32_t k;
    uint32_t label;
    uint32_t dest = UINT32_MAX;
    uint32_t call_target = 0;
    bool use_sym = false;
    CallVal *args = NULL;
    memset(&rtl, 0, sizeof(rtl));
    if (nexp + ncap != nparams ||
        (ncap > 0 &&
         !closure_env_layout(mod, target, nexp, ncap, NULL, &env_size,
                             &env_align))) {
        nc_set_err(c, "invalid closure invoke layout");
        return;
    }
    vp_disp = fn_frame_alloc(&used, 8u, 8u);
    args_disp = fn_frame_alloc(&used, 8u, 8u);
    retp_disp = fn_frame_alloc(&used, 8u, 8u);
    param_disp = (uint32_t *)calloc(nparams == 0 ? 1u : nparams,
                                    sizeof(uint32_t));
    env_offs = (uint32_t *)calloc(ncap == 0 ? 1u : ncap,
                                  sizeof(uint32_t));
    if (param_disp == NULL || env_offs == NULL) {
        free(param_disp);
        free(env_offs);
        nc_set_err(c, "out of memory emitting closure invoke");
        return;
    }
    if (ncap > 0 &&
        !closure_env_layout(mod, target, nexp, ncap, env_offs, &env_size,
                            &env_align)) {
        free(param_disp);
        free(env_offs);
        nc_set_err(c, "invalid closure environment layout");
        return;
    }
    for (k = 0; k < nparams; k++) {
        TypeLayout tl;
        if (!layout_type(mod, target->local_types[k], &tl)) {
            free(param_disp);
            free(env_offs);
            nc_set_err(c, "invalid closure parameter layout");
            return;
        }
        param_disp[k] = fn_frame_alloc(&used, tl.size, tl.align);
    }
    if (target->ret_type != TID_VOID) {
        if (!layout_type(mod, target->ret_type, &rtl)) {
            free(param_disp);
            free(env_offs);
            nc_set_err(c, "invalid closure return layout");
            return;
        }
        ret_tmp_disp = fn_frame_alloc(&used, rtl.size, rtl.align);
    }
    if (!call_stack_bytes_for(mod, target->ret_type, target->local_types,
                              nparams, &out_bytes)) {
        free(param_disp);
        free(env_offs);
        nc_set_err(c, "invalid closure target signature");
        return;
    }
    used = align_up_u32(used, 16u);
    out_area = align_up_u32(out_bytes, 16u);
    frame_size = used + out_area;
    if ((uint64_t)frame_size > 0x7FFF0000u) {
        free(param_disp);
        free(env_offs);
        nc_set_err(c, "closure invoke frame too large");
        return;
    }
    label = c->closure_labels[target_idx];
    x64_bind_label(&c->a, label);
    x64_push(&c->a, XRBP);
    x64_mov_rr(&c->a, true, XRBP, XRSP);
    x64_alu_ri32(&c->a, 5u, true, XRSP, (int32_t)frame_size);
    x64_mov_mr(&c->a, true, XRBP, mem_disp(vp_disp, 0), XRDI);
    x64_mov_mr(&c->a, true, XRBP, mem_disp(args_disp, 0), XRSI);
    x64_mov_mr(&c->a, true, XRBP, mem_disp(retp_disp, 0), XRDX);
    for (k = 0; k < nexp; k++) {
        TypeLayout tl;
        if (!layout_type(mod, target->local_types[k], &tl)) {
            free(param_disp);
            free(env_offs);
            nc_set_err(c, "invalid closure argument layout");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(args_disp, 0));
        x64_mov_rm(&c->a, true, XR11, XR10, (int32_t)(k * 8u));
        emit_copy_fixed(c, XRBP, mem_disp(param_disp[k], 0), XR11, 0,
                        tl.size);
    }
    for (k = 0; k < ncap; k++) {
        TypeLayout tl;
        if (!layout_type(mod, target->local_types[nexp + k], &tl)) {
            free(param_disp);
            free(env_offs);
            nc_set_err(c, "invalid closure capture layout");
            return;
        }
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(vp_disp, 0));
        emit_copy_fixed(c, XRBP, mem_disp(param_disp[nexp + k], 0), XR10,
                        (int32_t)env_offs[k], tl.size);
    }
    if (nparams > 0) {
        args = (CallVal *)calloc(nparams, sizeof(CallVal));
        if (args == NULL) {
            free(param_disp);
            free(env_offs);
            nc_set_err(c, "out of memory emitting closure invoke call");
            return;
        }
        for (k = 0; k < nparams; k++) {
            args[k] = cv_mem((int32_t)param_disp[k], 0,
                             target->local_types[k]);
        }
    }
    if ((target->flags & BC_FUNC_EXTERN) != 0) {
        use_sym = true;
        call_target = extern_func_sym(c, target_idx);
    } else {
        call_target = c->func_labels[target_idx];
    }
    if (target->ret_type != TID_VOID) {
        dest = ret_tmp_disp;
    }
    emit_call_generic(c, out_area, use_sym, call_target, target->ret_type,
                      args, nparams, dest, 0);
    free(args);
    free(param_disp);
    free(env_offs);
    if (target->ret_type != TID_VOID) {
        x64_mov_rm(&c->a, true, XR10, XRBP, mem_disp(retp_disp, 0));
        emit_copy_fixed(c, XR10, 0, XRBP, mem_disp(ret_tmp_disp, 0),
                        rtl.size);
    }
    (void)env_size;
    (void)env_align;
    x64_leave(&c->a);
    x64_ret(&c->a);
}

static void emit_main_wrapper(NCtx *c) {
    const BcModule *mod = c->mod;
    size_t start = x64_text_len(&c->a);
    size_t end;
    uint32_t ok = x64_new_label(&c->a);
    x64_push(&c->a, XRBP);
    x64_mov_rr(&c->a, true, XRBP, XRSP);
    x64_alu_ri32(&c->a, 5u, true, XRSP, 32);
    x64_mov_mr(&c->a, true, XRBP, -16, XRDI);
    x64_mov_mr(&c->a, true, XRBP, -24, XRSI);
    x64_tls_addr(&c->a, XR10, rt_sym(c, "rt_trap_report_frames"));
    x64_mov_ri32(&c->a, XRAX, c->trap_frames ? 1u : 0u);
    x64_mov_m8_r8(&c->a, XR10, 0, XRAX);
    x64_mov_rm(&c->a, false, XRDI, XRBP, -16);
    x64_mov_rm(&c->a, true, XRSI, XRBP, -24);
    x64_call_sym(&c->a, rt_sym(c, "rt_set_program_args"));
    if (mod->init_index != UINT32_MAX) {
        x64_call_label(&c->a, c->func_labels[mod->init_index]);
    }
    x64_call_label(&c->a, c->func_labels[mod->main_index]);
    x64_mov_mr(&c->a, false, XRBP, -32, XRAX);
    if (mod->fini_index != UINT32_MAX) {
        x64_call_label(&c->a, c->func_labels[mod->fini_index]);
    }
    x64_call_sym(&c->a, rt_sym(c, "rt_exc_pending_any"));
    x64_alu_ri32(&c->a, 4u, false, XRAX, 0xFF);
    x64_jcc_label(&c->a, XCC_JE, ok);
    x64_call_sym(&c->a, rt_sym(c, "rt_exc_trap_uncaught"));
    x64_bind_label(&c->a, ok);
    x64_mov_rm(&c->a, false, XRAX, XRBP, -32);
    x64_alu_ri32(&c->a, 4u, false, XRAX, 0xFF);
    x64_leave(&c->a);
    x64_ret(&c->a);
    end = x64_text_len(&c->a);
    x64_define_func_sym(&c->a, c->main_sym, start, end - start);
}

/* ------------------------------------------------------------------ */
/* Module setup / top-level entry points                               */
/* ------------------------------------------------------------------ */

static void native_ctx_clear(NCtx *c) {
    free(c->func_labels);
    free(c->func_syms);
    free(c->func_binds);
    free(c->tramp_labels);
    free(c->tramp_used);
    free(c->closure_labels);
    free(c->closure_used);
    free(c->closure_ncap);
    free(c->closure_ftype);
    free(c->str_syms);
    free(c->global_syms);
    free(c->funcname_syms);
    x64_free(&c->a);
    memset(c, 0, sizeof(*c));
}

static bool native_generate(NCtx *c, const BcModule *mod,
                            const NativeEmitOptions *opts, const char **err) {
    const char *source_path;
    uint32_t i;
    uint32_t dso;
    memset(c, 0, sizeof(*c));
    x64_init(&c->a);
    c->mod = mod;
    c->opts = opts;
    c->trap_frames = opts != NULL && opts->trap_frames;
    *err = NULL;
    if (mod == NULL || mod->ntypes < AEGIR_BUILTIN_TYPE_COUNT) {
        *err = "module missing builtin type table";
        native_ctx_clear(c);
        return false;
    }
    c->track_frames = c->trap_frames || module_has_throw(mod);
    source_path = (opts != NULL && opts->source_path != NULL)
                      ? opts->source_path
                      : "<unknown>";
    c->srcpath_sym = x64_rodata_sym(&c->a, "ag_source_path", source_path,
                                    strlen(source_path) + 1u, 1u);
    c->nl_sym = x64_rodata_sym(&c->a, "ag_nl_lit", "\n", 1u, 1u);
    c->str_syms = (uint32_t *)calloc(mod->nstrings == 0 ? 1u : mod->nstrings,
                                     sizeof(uint32_t));
    c->global_syms =
        (uint32_t *)calloc(mod->nglobals == 0 ? 1u : mod->nglobals,
                           sizeof(uint32_t));
    c->func_labels =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    c->func_syms =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    c->tramp_labels =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    c->tramp_used =
        (bool *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs, sizeof(bool));
    c->closure_labels =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    c->closure_used =
        (bool *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs, sizeof(bool));
    c->closure_ncap =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    c->closure_ftype =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    c->funcname_syms =
        (uint32_t *)calloc(mod->nfuncs == 0 ? 1u : mod->nfuncs,
                           sizeof(uint32_t));
    if (c->str_syms == NULL || c->global_syms == NULL ||
        c->func_labels == NULL || c->func_syms == NULL ||
        c->tramp_labels == NULL || c->tramp_used == NULL ||
        c->closure_labels == NULL || c->closure_used == NULL ||
        c->closure_ncap == NULL || c->closure_ftype == NULL ||
        c->funcname_syms == NULL) {
        *err = "out of memory emitting native module";
        native_ctx_clear(c);
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        c->func_labels[i] = UINT32_MAX;
        c->func_syms[i] = UINT32_MAX;
        c->tramp_labels[i] = UINT32_MAX;
        c->closure_labels[i] = UINT32_MAX;
        c->funcname_syms[i] = UINT32_MAX;
    }
    for (i = 0; i < mod->nstrings; i++) {
        char name[48];
        snprintf(name, sizeof(name), "ag_strtab_%u", (unsigned)i);
        c->str_syms[i] =
            x64_rodata_sym(&c->a, name, mod->strings[i].data,
                           mod->strings[i].len, 1u);
    }
    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeLayout tl;
        char name[48];
        TypeKind gk;
        snprintf(name, sizeof(name), "ag_g_%u", (unsigned)i);
        if (!layout_type(mod, g->type, &tl)) {
            *err = "invalid global type layout in native backend";
            native_ctx_clear(c);
            return false;
        }
        gk = (TypeKind)mod->types[g->type].kind;
        if ((g->flags & BC_GLOBAL_TLS) != 0) {
            uint8_t bytes[16];
            if (tl.size > sizeof(bytes)) {
                *err = "invalid thread-local global layout in native backend";
                native_ctx_clear(c);
                return false;
            }
            memset(bytes, 0, sizeof(bytes));
            if ((g->flags & BC_GLOBAL_STATIC) != 0) {
                if (gk == TY_BOOL) {
                    bytes[0] = g->init_bits != 0 ? 1u : 0u;
                } else if (gk == TY_I32 || gk == TY_U32) {
                    uint32_t v = (uint32_t)g->init_bits;
                    bytes[0] = (uint8_t)(v & 0xFFu);
                    bytes[1] = (uint8_t)((v >> 8) & 0xFFu);
                    bytes[2] = (uint8_t)((v >> 16) & 0xFFu);
                    bytes[3] = (uint8_t)((v >> 24) & 0xFFu);
                } else if (gk == TY_I64 || gk == TY_U64) {
                    uint64_t v = g->init_bits;
                    size_t k;
                    for (k = 0; k < 8u; k++) {
                        bytes[k] = (uint8_t)((v >> (8u * k)) & 0xFFu);
                    }
                }
            }
            c->global_syms[i] = x64_tls_sym(&c->a, name, bytes, tl.size,
                                            tl.align == 0 ? 1u : tl.align);
        } else if ((g->flags & BC_GLOBAL_STATIC) != 0 &&
                   (gk == TY_BOOL || gk == TY_I32 || gk == TY_I64 ||
                    gk == TY_U32 || gk == TY_U64) && tl.size <= 8u) {
            uint8_t bytes[8];
            memset(bytes, 0, sizeof(bytes));
            if (gk == TY_BOOL) {
                bytes[0] = g->init_bits != 0 ? 1u : 0u;
            } else if (gk == TY_I32 || gk == TY_U32) {
                uint32_t v = (uint32_t)g->init_bits;
                bytes[0] = (uint8_t)(v & 0xFFu);
                bytes[1] = (uint8_t)((v >> 8) & 0xFFu);
                bytes[2] = (uint8_t)((v >> 16) & 0xFFu);
                bytes[3] = (uint8_t)((v >> 24) & 0xFFu);
            } else {
                uint64_t v = g->init_bits;
                size_t k;
                for (k = 0; k < 8u; k++) {
                    bytes[k] = (uint8_t)((v >> (8u * k)) & 0xFFu);
                }
            }
            c->global_syms[i] = x64_data_sym(&c->a, name, bytes, tl.size,
                                             tl.align == 0 ? 1u : tl.align);
        } else {
            c->global_syms[i] =
                x64_bss_sym(&c->a, name, tl.size,
                            tl.align == 0 ? 1u : tl.align);
        }
    }
    dso = x64_bss_sym(&c->a, "__dso_handle", 8u, 8u);
    if (!c->a.failed) {
        c->a.syms[dso].bind = XSYM_WEAK;
        c->a.syms[dso].vis = XSYM_VIS_HIDDEN;
    }
    c->dso_sym = dso;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        c->func_labels[i] = x64_new_label(&c->a);
        if ((fn->flags & BC_FUNC_EXPORT) != 0) {
            char name[260];
            if (fn->name_len >= sizeof(name)) {
                *err = "function name too long in native backend";
                native_ctx_clear(c);
                return false;
            }
            memcpy(name, fn->name, fn->name_len);
            name[fn->name_len] = '\0';
            c->func_syms[i] =
                x64_new_func_sym(&c->a, name, XSYM_GLOBAL);
        } else {
            char name[48];
            snprintf(name, sizeof(name), "ag_fn_%u", (unsigned)i);
            c->func_syms[i] =
                x64_new_func_sym(&c->a, name, XSYM_LOCAL);
        }
    }
    if (c->track_frames) {
        for (i = 0; i < mod->nfuncs; i++) {
            const BcFunction *fn = &mod->funcs[i];
            char name[64];
            char fname[260];
            if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                continue;
            }
            if (fn->name_len >= sizeof(fname)) {
                *err = "function name too long in native backend";
                native_ctx_clear(c);
                return false;
            }
            memcpy(fname, fn->name, fn->name_len);
            fname[fn->name_len] = '\0';
            snprintf(name, sizeof(name), "ag_fn_name_%u", (unsigned)i);
            c->funcname_syms[i] =
                x64_rodata_sym(&c->a, name, fname, fn->name_len + 1u, 1u);
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            const BcInstr *ins = &fn->code[pc];
            uint32_t target;
            uint32_t ncap;
            TypeId ft;
            if ((BcOp)ins->op != BC_MAKE_CLOSURE) {
                continue;
            }
            target = ins->operand;
            ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
            ft = BC_CLOSURE_IMM_TYPE(ins->imm);
            if (target >= mod->nfuncs ||
                (mod->funcs[target].flags & BC_FUNC_EXTERN) != 0 ||
                (size_t)ft >= mod->ntypes ||
                mod->types[ft].kind != (uint32_t)TY_FN) {
                *err = "invalid closure target in native backend";
                native_ctx_clear(c);
                return false;
            }
            if (c->closure_used[target] &&
                (c->closure_ncap[target] != ncap ||
                 c->closure_ftype[target] != (uint32_t)ft)) {
                *err = "conflicting closure target in native backend";
                native_ctx_clear(c);
                return false;
            }
            c->closure_used[target] = true;
            c->closure_ncap[target] = ncap;
            c->closure_ftype[target] = (uint32_t)ft;
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (c->closure_used[i]) {
            c->closure_labels[i] = x64_new_label(&c->a);
        }
    }
    c->main_sym = x64_new_func_sym(&c->a, "main", XSYM_GLOBAL);
    if (c->a.failed) {
        *err = "out of memory generating native symbol tables";
        native_ctx_clear(c);
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        emit_function(c, fn, i);
        if (c->failed) {
            *err = c->err != NULL ? c->err : "native code generation failed";
            native_ctx_clear(c);
            return false;
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (c->tramp_used[i]) {
            emit_trampoline(c, i);
            if (c->failed) {
                *err = c->err != NULL ? c->err
                                      : "native trampoline generation failed";
                native_ctx_clear(c);
                return false;
            }
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (c->closure_used[i]) {
            emit_closure_invoke(c, i);
            if (c->failed) {
                *err = c->err != NULL ? c->err
                                      : "native closure generation failed";
                native_ctx_clear(c);
                return false;
            }
        }
    }
    if (mod->main_index >= mod->nfuncs ||
        c->func_labels[mod->main_index] == UINT32_MAX) {
        *err = "native backend missing defined main function";
        native_ctx_clear(c);
        return false;
    }
    emit_main_wrapper(c);
    if (c->failed || c->a.failed) {
        *err = c->err != NULL ? c->err : "native module generation failed";
        native_ctx_clear(c);
        return false;
    }
    return true;
}

bool emit_native_object(const BcModule *mod, const NativeEmitOptions *opts,
                        uint8_t **out_data, size_t *out_len, const char **err) {
    NCtx c;
    const char *local_err = NULL;
    if (out_data == NULL || out_len == NULL) {
        return false;
    }
    *out_data = NULL;
    *out_len = 0;
#if !defined(__x86_64__) || !defined(__linux__)
    (void)mod;
    (void)opts;
    if (err != NULL) {
        *err = "native machine-code backend requires an x86-64 Linux host";
    }
    return false;
#else
    if (err == NULL) {
        err = &local_err;
    }
    if (!native_generate(&c, mod, opts, err)) {
        return false;
    }
    if (!x64_finish_object(&c.a, out_data, out_len, err)) {
        native_ctx_clear(&c);
        return false;
    }
    native_ctx_clear(&c);
    return true;
#endif
}

static bool emit_native_asm_impl(const BcModule *mod,
                                 const NativeEmitOptions *opts,
                                 char **out_text, size_t *out_len,
                                 const char **err) {
    NCtx c;
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    size_t i;
    const char *local_err = NULL;
#define AASM(str) do { \
    const char *s_ = (str); size_t n_ = strlen(s_); \
    if (len + n_ + 1u > cap) { \
        size_t nc_ = cap == 0 ? 1024u : cap * 2u; \
        while (nc_ < len + n_ + 1u) { nc_ *= 2u; } \
        { char *tmp_ = (char *)realloc(buf, nc_); \
          if (tmp_ == NULL) { free(buf); *err = "out of memory"; return false; } \
          buf = tmp_; cap = nc_; } \
    } \
    memcpy(buf + len, s_, n_); len += n_; buf[len] = '\0'; \
} while (0)
    if (out_text == NULL || out_len == NULL) {
        return false;
    }
    *out_text = NULL;
    *out_len = 0;
    if (err == NULL) {
        err = &local_err;
    }
    if (!native_generate(&c, mod, opts, err)) {
        return false;
    }
    AASM("# Aegir native backend (x86-64 Linux) deterministic assembly listing\n");
    {
        char line[256];
        snprintf(line, sizeof(line), "# version %s abi %u ir %u\n",
                 AEGIR_VERSION, (unsigned)AEGIR_RT_ABI_VERSION,
                 (unsigned)BC_VERSION);
        AASM(line);
    }
    AASM(".text\n");
    for (i = 0; i < c.a.text_len; i += 16u) {
        size_t k;
        char line[128];
        size_t pos = (size_t)snprintf(line, sizeof(line), "  %06zx:", i);
        for (k = 0; k < 16u && i + k < c.a.text_len; k++) {
            pos += (size_t)snprintf(line + pos, sizeof(line) - pos, " %02x",
                                    (unsigned)c.a.text[i + k]);
        }
        snprintf(line + pos, sizeof(line) - pos, "\n");
        AASM(line);
    }
    AASM(".symbols\n");
    for (i = 0; i < c.a.nsyms; i++) {
        const X64Sym *s = &c.a.syms[i];
        char line[512];
        snprintf(line, sizeof(line),
                 "  %s section=%u offset=%llu size=%llu bind=%u type=%u\n",
                 s->name, (unsigned)s->section,
                 (unsigned long long)s->offset,
                 (unsigned long long)s->size, (unsigned)s->bind,
                 (unsigned)s->type);
        AASM(line);
    }
    AASM(".relocations\n");
    for (i = 0; i < c.a.nrelocs; i++) {
        const X64Reloc *r = &c.a.relocs[i];
        char line[256];
        snprintf(line, sizeof(line), "  text+%zu sym=%u type=%u addend=%lld\n",
                 r->offset, (unsigned)r->sym, (unsigned)r->type,
                 (long long)r->addend);
        AASM(line);
    }
    native_ctx_clear(&c);
    *out_text = buf;
    *out_len = len;
    return true;
#undef AASM
}

bool emit_native_asm(const BcModule *mod, const NativeEmitOptions *opts,
                     char **out_text, size_t *out_len, const char **err) {
#if !defined(__x86_64__) || !defined(__linux__)
    (void)mod;
    (void)opts;
    (void)out_text;
    (void)out_len;
    if (err != NULL) {
        *err = "native machine-code backend requires an x86-64 Linux host";
    }
    return false;
#else
    return emit_native_asm_impl(mod, opts, out_text, out_len, err);
#endif
}
