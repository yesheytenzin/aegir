#include "ir/bytecode.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"
#include "sema/sema.h"

typedef struct VNode {
    int32_t next; /* -1 = empty stack */
    uint32_t depth;
    uint8_t type;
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

static int64_t bits_to_i64(uint64_t u) {
    int64_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static bool v_push(Verifier *v, int32_t *head, Type t) {
    VNode *n;
    if (v->node_used >= v->node_cap) {
        return false;
    }
    n = &v->nodes[v->node_used];
    n->next = *head;
    n->depth = (*head < 0) ? 1u : (v->nodes[*head].depth + 1u);
    n->type = (uint8_t)t;
    *head = (int32_t)v->node_used;
    v->node_used++;
    return true;
}

static bool v_pop_expect(Verifier *v, int32_t *head, Type expect,
                         const char **err) {
    VNode *n;
    if (*head < 0) {
        return vfail(err, "stack underflow");
    }
    n = &v->nodes[*head];
    if ((Type)n->type != expect) {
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

static bool type_valid_value(Type t) {
    return t == TY_BOOL || t == TY_I32 || t == TY_I64 || t == TY_U32 ||
           t == TY_U64 || t == TY_STR;
}

static bool type_valid_ret(Type t) {
    return t == TY_VOID || type_valid_value(t);
}

static Type op_int_type(BcOp op) {
    switch (op) {
    case BC_ADD_I32:
    case BC_SUB_I32:
    case BC_MUL_I32:
    case BC_DIV_I32:
    case BC_MOD_I32:
    case BC_EQ_I32:
    case BC_NE_I32:
    case BC_LT_I32:
    case BC_LE_I32:
    case BC_GT_I32:
    case BC_GE_I32:
        return TY_I32;
    case BC_ADD_I64:
    case BC_SUB_I64:
    case BC_MUL_I64:
    case BC_DIV_I64:
    case BC_MOD_I64:
    case BC_EQ_I64:
    case BC_NE_I64:
    case BC_LT_I64:
    case BC_LE_I64:
    case BC_GT_I64:
    case BC_GE_I64:
        return TY_I64;
    case BC_ADD_U32:
    case BC_SUB_U32:
    case BC_MUL_U32:
    case BC_DIV_U32:
    case BC_MOD_U32:
    case BC_EQ_U32:
    case BC_NE_U32:
    case BC_LT_U32:
    case BC_LE_U32:
    case BC_GT_U32:
    case BC_GE_U32:
        return TY_U32;
    case BC_ADD_U64:
    case BC_SUB_U64:
    case BC_MUL_U64:
    case BC_DIV_U64:
    case BC_MOD_U64:
    case BC_EQ_U64:
    case BC_NE_U64:
    case BC_LT_U64:
    case BC_LE_U64:
    case BC_GT_U64:
    case BC_GE_U64:
        return TY_U64;
    default:
        return TY_UNKNOWN;
    }
}

static bool op_is_arith(BcOp op) {
    switch (op) {
    case BC_ADD_I32: case BC_ADD_I64: case BC_ADD_U32: case BC_ADD_U64:
    case BC_SUB_I32: case BC_SUB_I64: case BC_SUB_U32: case BC_SUB_U64:
    case BC_MUL_I32: case BC_MUL_I64: case BC_MUL_U32: case BC_MUL_U64:
    case BC_DIV_I32: case BC_DIV_I64: case BC_DIV_U32: case BC_DIV_U64:
    case BC_MOD_I32: case BC_MOD_I64: case BC_MOD_U32: case BC_MOD_U64:
        return true;
    default:
        return false;
    }
}

static bool op_is_cmp(BcOp op) {
    switch (op) {
    case BC_EQ_I32: case BC_EQ_I64: case BC_EQ_U32: case BC_EQ_U64:
    case BC_NE_I32: case BC_NE_I64: case BC_NE_U32: case BC_NE_U64:
    case BC_LT_I32: case BC_LT_I64: case BC_LT_U32: case BC_LT_U64:
    case BC_LE_I32: case BC_LE_I64: case BC_LE_U32: case BC_LE_U64:
    case BC_GT_I32: case BC_GT_I64: case BC_GT_U32: case BC_GT_U64:
    case BC_GE_I32: case BC_GE_I64: case BC_GE_U32: case BC_GE_U64:
        return true;
    default:
        return false;
    }
}

static bool validate_function_shape(const BcModule *mod, uint32_t fi,
                                    const char **err) {
    const BcFunction *fn = &mod->funcs[fi];
    uint32_t j;
    if (!type_valid_ret(fn->ret_type)) {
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
        if (!type_valid_value(fn->local_types[j])) {
            return vfail(err, "invalid local type");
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
            if (ins->imm != 0 || ins->operand >= (uint32_t)BI_COUNT) {
                return vfail(err, "builtin id out of range");
            }
            break;
        case BC_NOP:
        case BC_POP:
        case BC_NEG_I32:
        case BC_NEG_I64:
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
    while (a >= 0 && b >= 0) {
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
    bool ok = false;

    memset(&v, 0, sizeof(v));
    memset(&ss, 0, sizeof(ss));
    v.mod = mod;
    v.fn = fn;
    v.node_cap = fn->code_len + 1u;
    if (util_mul_overflow((size_t)v.node_cap, sizeof(VNode), &node_bytes) ||
        util_mul_overflow((size_t)fn->code_len, sizeof(int32_t), &head_bytes) ||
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
            Type int_ty;
            bool fallthrough = true;
            uint32_t target = UINT32_MAX;
            bool has_target = false;

            if (op == BC_NOP) {
                /* no stack effect */
            } else if (op == BC_PUSH_I32) {
                if (!v_push(&v, &out_head, TY_I32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_I64) {
                if (!v_push(&v, &out_head, TY_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_U32) {
                if (!v_push(&v, &out_head, TY_U32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_U64) {
                if (!v_push(&v, &out_head, TY_U64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_BOOL) {
                if (!v_push(&v, &out_head, TY_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_PUSH_STR) {
                if (!v_push(&v, &out_head, TY_STR)) {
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
            } else if (op == BC_POP) {
                if (!v_pop_any(&v, &out_head, err)) {
                    goto cleanup;
                }
            } else if (op == BC_NEG_I32) {
                if (!v_pop_expect(&v, &out_head, TY_I32, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TY_I32)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_NEG_I64) {
                if (!v_pop_expect(&v, &out_head, TY_I64, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TY_I64)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_NOT_BOOL) {
                if (!v_pop_expect(&v, &out_head, TY_BOOL, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TY_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_EQ_BOOL || op == BC_NE_BOOL) {
                if (!v_pop_expect(&v, &out_head, TY_BOOL, err) ||
                    !v_pop_expect(&v, &out_head, TY_BOOL, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head, TY_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op_is_arith(op) || op_is_cmp(op)) {
                int_ty = op_int_type(op);
                if (int_ty == TY_UNKNOWN) {
                    (void)vfail(err, "invalid typed binary opcode");
                    goto cleanup;
                }
                if (!v_pop_expect(&v, &out_head, int_ty, err) ||
                    !v_pop_expect(&v, &out_head, int_ty, err)) {
                    goto cleanup;
                }
                if (!v_push(&v, &out_head,
                            op_is_arith(op) ? int_ty : TY_BOOL)) {
                    (void)vfail(err, "verifier node overflow");
                    goto cleanup;
                }
            } else if (op == BC_JMP) {
                fallthrough = false;
                has_target = true;
                target = ins->operand;
            } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
                if (!v_pop_expect(&v, &out_head, TY_BOOL, err)) {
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
                if (callee->ret_type != TY_VOID) {
                    if (!v_push(&v, &out_head, callee->ret_type)) {
                        (void)vfail(err, "verifier node overflow");
                        goto cleanup;
                    }
                }
            } else if (op == BC_CALL_BUILTIN) {
                const BuiltinSig *sig = &SEMA_BUILTINS[ins->operand];
                if (sig->has_param) {
                    if (!v_pop_expect(&v, &out_head, sig->param_type, err)) {
                        goto cleanup;
                    }
                }
            } else if (op == BC_RETURN_VALUE) {
                if (fn->ret_type == TY_VOID) {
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
                if (fn->ret_type != TY_VOID) {
                    (void)vfail(err, "void return in value function");
                    goto cleanup;
                }
                if (out_head != -1) {
                    (void)vfail(err, "stack not empty at return");
                    goto cleanup;
                }
                fallthrough = false;
            } else if (op == BC_TRAP_INTERNAL) {
                if (out_head != -1) {
                    (void)vfail(err, "stack not empty at trap");
                    goto cleanup;
                }
                fallthrough = false;
            } else {
                (void)vfail(err, "unknown opcode");
                goto cleanup;
            }

            if (has_target) {
                if (!ss_seed(&v, &ss, target, out_head, err)) {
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
            uint32_t seed_pc = fn->code_len;
            for (pc = 0; pc < fn->code_len; pc++) {
                if (!ss.visited[pc]) {
                    seed_pc = pc;
                    break;
                }
            }
            if (seed_pc == fn->code_len) {
                break;
            }
            if (!ss_seed(&v, &ss, seed_pc, -1, err)) {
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

bool bc_verify(const BcModule *mod, const char **err) {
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
        return vfail(err, "module has no functions");
    }
    if (mod->main_index >= mod->nfuncs) {
        return vfail(err, "main index out of range");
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
    for (i = 0; i < mod->nfuncs; i++) {
        if (!validate_function_shape(mod, i, err)) {
            return false;
        }
    }
    {
        const BcFunction *main_fn = &mod->funcs[mod->main_index];
        if (main_fn->ret_type != TY_I32 || main_fn->nparams != 0) {
            return vfail(err, "invalid main signature in module");
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (!verify_cfg(mod, &mod->funcs[i], err)) {
            return false;
        }
    }
    return true;
}
