#include "codegen/bc_analysis.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"
#include "ir/builtins.h"
#include "ir/bytecode.h"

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
/* Stack analysis                                                      */
/* ------------------------------------------------------------------ */

void analysis_free(FnAnalysis *a) {
    free(a->depth);
    free(a->types);
    free(a->reachable);
    free(a->edge_target);
    memset(a, 0, sizeof(*a));
}

bool binary_type(const BcOp op, TypeId *ty, bool *is_cmp) {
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

/* Net stack effect and terminal/jump behavior without type details. */
static bool ins_effect(const BcModule *mod, const BcFunction *fn,
                       const BcInstr *ins, int32_t *out_net, bool *out_terminal,
                       bool *out_jump, bool *out_cond, uint32_t *out_target) {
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
    } else if (op == BC_SLOT_LOAD || op == BC_SLOT_REF) {
        net = -1;
    } else if (op == BC_SLOT_RESERVE) {
        net = -2;
    } else if (op == BC_BOX_FREE || op == BC_STR_RELEASE) {
        net = -1;
    } else if (op == BC_BOX_NONNULL || op == BC_STR_RETAIN) {
        net = 0;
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
            *out_terminal = false;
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
        } else if (op == BC_FIELD_REF) {
            net = 0;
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
        } else if (op == BC_MAKE_CLOSURE) {
            net = 1 - (int32_t)BC_CLOSURE_IMM_NCAP(ins->imm);
        } else if (op == BC_CALL_FN) {
            const BcTypeDef *ftd = &mod->types[ins->operand];
            net = -((int32_t)ftd->nfields + 1) +
                  (ftd->base == (TypeId)TID_VOID ? 0 : 1);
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
        *out_net = net;
        goto check_fn;
    }
    *out_net = net;
check_fn:
    (void)fn;
    return true;
}

bool analyze_function(const BcModule *mod, const BcFunction *fn,
                             FnAnalysis *out, const char **err) {
    size_t depth_bytes = 0;
    size_t reach_bytes = 0;
    size_t target_bytes = 0;
    uint32_t *queue = NULL;
    uint32_t qhead = 0;
    uint32_t qtail = 0;
    uint32_t pc;
    uint32_t out_index;

    memset(out, 0, sizeof(*out));
    if (fn->code_len == 0 || fn->code == NULL) {
        *err = "function has no code";
        return false;
    }
    if (util_mul_overflow((size_t)fn->code_len, sizeof(int32_t),
                          &depth_bytes) ||
        util_mul_overflow((size_t)fn->code_len, sizeof(bool), &reach_bytes) ||
        util_mul_overflow((size_t)fn->code_len, sizeof(bool), &target_bytes)) {
        *err = "analysis allocation overflow";
        return false;
    }
    out->depth = (int32_t *)malloc(depth_bytes);
    out->types = NULL;
    out->reachable = (bool *)calloc((size_t)fn->code_len, sizeof(bool));
    out->edge_target = (bool *)calloc((size_t)fn->code_len, sizeof(bool));
    queue = (uint32_t *)malloc((size_t)fn->code_len * sizeof(uint32_t));
    if (out->depth == NULL || out->reachable == NULL ||
        out->edge_target == NULL || queue == NULL) {
        free(queue);
        analysis_free(out);
        *err = "out of memory analyzing function";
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
        bool terminal = false;
        bool jump = false;
        bool cond = false;
        uint32_t target = 0;
        int32_t after;
        if (!ins_effect(mod, fn, &fn->code[cur], &net, &terminal, &jump,
                        &cond, &target)) {
            free(queue);
            analysis_free(out);
            *err = "unknown opcode during analysis";
            return false;
        }
        after = out->depth[cur] + net;
        if (after < 0) {
            free(queue);
            analysis_free(out);
            *err = "negative stack depth during analysis";
            return false;
        }
        if ((uint32_t)after > out->max_depth) {
            out->max_depth = (uint32_t)after;
        }
        if (jump) {
            if (target >= fn->code_len) {
                free(queue);
                analysis_free(out);
                *err = "jump target out of range during analysis";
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
                *err = "fallthrough past end during analysis";
                return false;
            }
            if (!out->reachable[cur + 1u]) {
                out->reachable[cur + 1u] = true;
                out->depth[cur + 1u] = after;
                queue[qtail++] = cur + 1u;
            }
        } else if (!terminal && jump && !cond) {
            /* unconditional jump: no fallthrough */
        } else if (!terminal && cond) {
            if (cur + 1u >= fn->code_len) {
                free(queue);
                analysis_free(out);
                *err = "fallthrough past end during analysis";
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
        if (util_mul_overflow((size_t)fn->code_len, (size_t)md,
                              &type_bytes) ||
            util_mul_overflow(type_bytes, sizeof(TypeId), &type_bytes)) {
            analysis_free(out);
            *err = "type analysis overflow";
            return false;
        }
        out->types = (TypeId *)calloc(1, type_bytes);
        if (out->types == NULL) {
            analysis_free(out);
            *err = "out of memory analyzing stack types";
            return false;
        }
        /* Record max_depth as actual stride capacity (at least 1). */
        out->max_depth = md;
        for (i = 0; i < fn->code_len; i++) {
            if (out->reachable[i]) {
                out->depth[i] = -1; /* mark for second pass */
            }
        }
    }
    /* Second pass: typed stack propagation. */
    {
        size_t type_bytes = 0;
        uint32_t md = out->max_depth;
        TypeId *scratch = NULL;
        TypeId *next = NULL;
        uint32_t *queue2 = NULL;
        uint32_t h = 0;
        uint32_t t = 0;
        if (util_mul_overflow((size_t)fn->code_len, sizeof(uint32_t),
                              &type_bytes)) {
            analysis_free(out);
            *err = "analysis overflow";
            return false;
        }
        scratch = (TypeId *)malloc((size_t)md * sizeof(TypeId));
        next = (TypeId *)malloc((size_t)md * sizeof(TypeId));
        queue2 = (uint32_t *)malloc(type_bytes);
        if (scratch == NULL || next == NULL || queue2 == NULL) {
            free(scratch);
            free(next);
            free(queue2);
            analysis_free(out);
            *err = "out of memory during typed analysis";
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
            uint32_t k;
            if (d > 0) {
                memcpy(scratch, &out->types[(size_t)cur * md],
                       (size_t)d * sizeof(TypeId));
            }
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
                if (nd <= 0) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd--;
            } else if (op == BC_GLOBAL_LOAD) {
                if (ins.operand >= mod->nglobals) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "invalid global load";
                    return false;
                }
                scratch[nd++] = mod->globals[ins.operand].type;
            } else if (op == BC_GLOBAL_STORE) {
                if (ins.operand >= mod->nglobals || nd <= 0) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "invalid global store";
                    return false;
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
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2; scratch[nd++] = TID_BOOL;
            } else if (op == BC_EQ_STR || op == BC_NE_STR ||
                       op == BC_LT_STR || op == BC_LE_STR ||
                       op == BC_GT_STR || op == BC_GE_STR) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2; scratch[nd++] = TID_BOOL;
            } else if (op == BC_STR_GET) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2; scratch[nd++] = TID_I32;
            } else if (op == BC_STR_FROM) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = TID_STR;
            } else if (op == BC_ARRAY_NEW) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < (int32_t)td->array_len) { free(scratch);
                    free(next); free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                nd -= (int32_t)td->array_len;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_ARRAY_GET || op == BC_ARRAY_GET_NC) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
                scratch[nd++] = td->base;
            } else if (op == BC_ARRAY_SET_LOCAL ||
                       op == BC_ARRAY_SET_LOCAL_NC) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
                (void)td;
            } else if (op == BC_SLOT_LOAD) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_SLOT_RESERVE) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
            } else if (op == BC_BOX_FREE || op == BC_STR_RELEASE) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 1;
            } else if (op == BC_BOX_NONNULL) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = TID_BOOL;
            } else if (op == BC_STR_RETAIN) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = TID_STR;
            } else if (op == BC_SLOT_REF || op == BC_FIELD_REF) {
                bool is_field = op == BC_FIELD_REF;
                TypeId ref_ty = bc_ref_type(
                    mod,
                    is_field ? mod->types[ins.operand]
                                   .field_types[(uint32_t)(ins.imm >> 32)]
                             : (TypeId)ins.operand,
                    (ins.imm & 1u) != 0);
                if (ref_ty == TID_INVALID) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "missing reference type";
                    return false;
                }
                if (nd < (is_field ? 1 : 2)) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false;
                }
                nd -= is_field ? 1 : 2;
                scratch[nd++] = ref_ty;
            } else if (op == BC_SLOT_STORE) {
                if (nd < 3) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 3;
            } else if (op == BC_SLOT_GET_OPT) {
                if (nd < 3) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 3;
                scratch[nd++] = (TypeId)ins.imm;
            } else if (op == BC_SLOT_TRY_PUSH) {
                if (nd < 4) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 4;
                scratch[nd++] = TID_I64;
            } else if (op == BC_MAKE_SLICE || op == BC_PTR_NULL) {
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_SLICE_NEW) {
                if (nd < (int32_t)ins.imm) { free(scratch); free(next);
                    free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                for (k = 0; k < (uint32_t)ins.imm; k++) {
                    scratch[nd - 1 - (int32_t)k] = mod->types[ins.operand].base;
                }
                nd -= (int32_t)ins.imm;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_SLICE_GET) {
                TypeId st;
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                st = scratch[nd - 2];
                if ((size_t)st >= mod->ntypes ||
                    !is_slice_kind(mod, st)) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "invalid slice get type";
                    return false;
                }
                nd -= 2;
                scratch[nd++] = mod->types[st].base;
            } else if (op == BC_SLICE_SET) {
                if (nd < 3) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 3;
            } else if (op == BC_SLICE_RANGE) {
                TypeId st;
                if (nd < 3) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                st = scratch[nd - 3];
                if ((size_t)st >= mod->ntypes ||
                    !is_slice_kind(mod, st)) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "invalid slice range type";
                    return false;
                }
                nd -= 3;
                scratch[nd++] = st;
            } else if (op == BC_SLICE_LEN) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = TID_I64;
            } else if (op == BC_PTR_ADD || op == BC_PTR_SUB) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (binary_type(op, &(TypeId){0}, &(bool){false})) {
                TypeId bt;
                bool is_cmp;
                (void)binary_type(op, &bt, &is_cmp);
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
                scratch[nd++] = is_cmp ? TID_BOOL : bt;
            } else if (op == BC_JMP) {
                jump = true;
                target = ins.operand;
            } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd--;
                jump = true;
                cond = true;
                target = ins.operand;
            } else if (op == BC_CALL) {
                const BcFunction *callee = &mod->funcs[ins.operand];
                if (nd < (int32_t)callee->nparams) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false;
                }
                nd -= (int32_t)callee->nparams;
                if (callee->ret_type != TID_VOID) {
                    scratch[nd++] = callee->ret_type;
                }
            } else if (op == BC_CALL_BUILTIN) {
                uint32_t np = 0;
                TypeId rty = TID_VOID;
                if (!bc_builtin_shape(mod, ins.operand, ins.imm, &np, &rty) ||
                    nd < (int32_t)np) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false;
                }
                nd -= (int32_t)np;
                if (rty != TID_VOID) {
                    scratch[nd++] = rty;
                }
            } else if (op == BC_PUSH_FN) {
                if (nd >= (int32_t)md) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack overflow";
                    return false;
                }
                scratch[nd++] = (TypeId)ins.imm;
            } else if (op == BC_CALL_INDIRECT) {
                const BcTypeDef *ftd = &mod->types[ins.operand];
                if (nd < (int32_t)(ftd->nfields + 1u)) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false;
                }
                nd -= (int32_t)(ftd->nfields + 1u);
                if (ftd->base != TID_VOID) {
                    scratch[nd++] = ftd->base;
                }
            } else if (op == BC_STRUCT_NEW) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < (int32_t)td->nfields) { free(scratch); free(next);
                    free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                nd -= (int32_t)td->nfields;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_ENUM_NEW) {
                uint32_t nargs = (uint32_t)(ins.imm >> 32);
                if (nd < (int32_t)nargs) { free(scratch); free(next);
                    free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                nd -= (int32_t)nargs;
                scratch[nd++] = (TypeId)ins.operand;
            } else if (op == BC_FIELD_GET) {
                const BcTypeDef *td = &mod->types[ins.operand];
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = td->field_types[ins.imm];
            } else if (op == BC_FIELD_SET) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
            } else if (op == BC_FIELD_SET_LOCAL) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 1;
            } else if (op == BC_FIELD_SET_REF) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
            } else if (op == BC_ENUM_TAG) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = TID_U32;
            } else if (op == BC_ENUM_PAYLOAD) {
                const BcTypeDef *td = &mod->types[ins.operand];
                uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
                uint32_t field = (uint32_t)(ins.imm >> 32);
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = td->variants[variant].field_types[field];
            } else if (op == BC_MAKE_REF) {
                TypeId ref_ty = bc_ref_type(
                    mod, fn->local_types[ins.operand], ins.imm != 0);
                if (ref_ty == TID_INVALID) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "missing reference type";
                    return false;
                }
                scratch[nd++] = ref_ty;
            } else if (op == BC_MAKE_GLOBAL_REF) {
                TypeId ref_ty;
                if (ins.operand >= mod->nglobals) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "invalid global reference";
                    return false;
                }
                ref_ty = bc_ref_type(mod, mod->globals[ins.operand].type,
                                       ins.imm != 0);
                if (ref_ty == TID_INVALID) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "missing reference type";
                    return false;
                }
                scratch[nd++] = ref_ty;
            } else if (op == BC_DEREF_LOAD) {
                TypeId ref_ty;
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                ref_ty = scratch[nd - 1];
                if ((size_t)ref_ty >= (size_t)mod->ntypes ||
                    (!is_ref_kind(mod, ref_ty) &&
                     !is_ptr_kind(mod, ref_ty))) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "deref non-reference";
                    return false;
                }
                scratch[nd - 1] = mod->types[ref_ty].base;
            } else if (op == BC_DEREF_STORE) {
                if (nd < 2) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd -= 2;
            } else if (op == BC_CAST) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                scratch[nd - 1] = (TypeId)ins.operand;
            } else if (op == BC_SPAWN) {
                const BcFunction *callee = &mod->funcs[ins.operand];
                uint32_t nargs = (uint32_t)(ins.imm & BC_SPAWN_NARGS_MASK);
                if (nd < (int32_t)nargs) { free(scratch); free(next);
                    free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                nd -= (int32_t)nargs;
                scratch[nd++] = TID_THREAD;
                (void)callee;
            } else if (op == BC_SCOPE_ENTER || op == BC_SCOPE_EXIT ||
                       op == BC_SCOPE_TRACK || op == BC_SELECT_BEGIN) {
                /* no stack effect */
            } else if (op == BC_SELECT_ARM) {
                int32_t pops = ins.operand <= 1u ? 2 :
                               (ins.operand == 2u ? 1 : 0);
                if (ins.operand > 3u || nd < pops) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false;
                }
                nd -= pops;
            } else if (op == BC_SELECT_RUN) {
                scratch[nd++] = TID_I64;
            } else if (op == BC_MAKE_CLOSURE) {
                uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins.imm);
                if (nd < (int32_t)ncap) { free(scratch); free(next);
                    free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                nd -= (int32_t)ncap;
                scratch[nd++] = BC_CLOSURE_IMM_TYPE(ins.imm);
            } else if (op == BC_CALL_FN) {
                const BcTypeDef *ftd = &mod->types[ins.operand];
                if (nd < (int32_t)(ftd->nfields + 1u)) { free(scratch);
                    free(next); free(queue2); analysis_free(out);
                    *err = "type stack underflow"; return false; }
                nd -= (int32_t)(ftd->nfields + 1u);
                if (ftd->base != (TypeId)TID_VOID) {
                    scratch[nd++] = (TypeId)ftd->base;
                }
            } else if (op == BC_CONTRACT_CHECK) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd--;
            } else if (op == BC_RETURN_VALUE) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                nd--;
                terminal = true;
            } else if (op == BC_RETURN_VOID || op == BC_TRAP_INTERNAL) {
                terminal = true;
            } else if (op == BC_THROW) {
                if (nd < 1) { free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "type stack underflow";
                    return false; }
                if (scratch[nd - 1] != (TypeId)ins.operand) {
                    free(scratch); free(next); free(queue2);
                    analysis_free(out); *err = "throw operand type mismatch";
                    return false;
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
                free(scratch); free(next); free(queue2);
                analysis_free(out); *err = "unknown opcode during typed analysis";
                return false;
            }
            /* structural jump detection uses same rules */
            if (op == BC_JMP) { jump = true; target = ins.operand; }
            else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
                jump = true; cond = true; target = ins.operand;
            }
            if (jump) {
                if (reset_target) {
                    if (out->depth[target] < 0) {
                        out->depth[target] = 0;
                        queue2[t++] = target;
                    } else if (out->depth[target] != 0) {
                        free(scratch); free(next); free(queue2);
                        analysis_free(out);
                        *err = "inconsistent exception handler depth";
                        return false;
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
                if (out->depth[fall] < 0) {
                    out->depth[fall] = nd;
                    if (nd > 0) {
                        memcpy(&out->types[(size_t)fall * md], scratch,
                               (size_t)nd * sizeof(TypeId));
                    }
                    queue2[t++] = fall;
                }
            }
            (void)k;
            (void)next;
        }
        free(scratch);
        free(next);
        free(queue2);
    }
    /* Rebuild reachable flags from depth after second pass. */
    for (pc = 0; pc < fn->code_len; pc++) {
        out->reachable[pc] = out->depth[pc] >= 0;
    }
    (void)out_index;
    return true;
}

TypeId stack_type_before(const FnAnalysis *a, uint32_t pc,
                                uint32_t depth, int32_t idx) {
    if (idx < 0 || (uint32_t)idx >= (uint32_t)depth) {
        return TID_INVALID;
    }
    return a->types[(size_t)pc * a->max_depth + (uint32_t)idx];
}

