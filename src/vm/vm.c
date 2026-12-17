#include "vm/vm.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/io.h"
#include "common/util.h"
#include "sema/sema.h"

#define VM_MAX_CALL_DEPTH 1024u
#define VM_INITIAL_STACK 256u

typedef struct Value {
    Type type;
    union {
        int32_t i32;
        int64_t i64;
        uint32_t u32;
        uint64_t u64;
        bool b;
        struct {
            const uint8_t *data;
            uint32_t len;
        } str;
    } v;
} Value;

typedef struct Frame {
    uint32_t func_idx;
    uint32_t pc;
    size_t base;
    Value *locals;
    uint32_t local_count;
} Frame;

typedef struct VmState {
    const BcModule *mod;
    Value *stack;
    size_t sp;
    size_t stack_cap;
    Frame *frames; /* fixed array of VM_MAX_CALL_DEPTH entries */
    size_t depth;
} VmState;

const char *vm_trap_line(TrapCode trap) {
    switch (trap) {
    case VM_TRAP_R0000:
        return "runtime error[R0000]: internal VM error";
    case VM_TRAP_R0001_DIV:
        return "runtime error[R0001]: division by zero";
    case VM_TRAP_R0001_MOD:
        return "runtime error[R0001]: modulo by zero";
    case VM_TRAP_R0002:
        return "runtime error[R0002]: integer overflow";
    case VM_TRAP_R0003:
        return "runtime error[R0003]: call depth limit exceeded";
    case VM_TRAP_NONE:
    default:
        return "";
    }
}

static Value make_i32(int32_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TY_I32;
    out.v.i32 = v;
    return out;
}

static Value make_i64(int64_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TY_I64;
    out.v.i64 = v;
    return out;
}

static Value make_u32(uint32_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TY_U32;
    out.v.u32 = v;
    return out;
}

static Value make_u64(uint64_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TY_U64;
    out.v.u64 = v;
    return out;
}

static Value make_bool(bool v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TY_BOOL;
    out.v.b = v;
    return out;
}

static Value make_str(const uint8_t *data, uint32_t len) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TY_STR;
    out.v.str.data = data;
    out.v.str.len = len;
    return out;
}

static int64_t bits_to_i64(uint64_t u) {
    int64_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static bool vm_push(VmState *vm, Value val, TrapCode *trap) {
    if (vm->sp == vm->stack_cap) {
        size_t new_cap = vm->stack_cap == 0 ? VM_INITIAL_STACK
                                            : vm->stack_cap * 2u;
        size_t bytes = 0;
        Value *tmp;
        if (new_cap < vm->stack_cap ||
            util_mul_overflow(new_cap, sizeof(Value), &bytes)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        tmp = (Value *)realloc(vm->stack, bytes);
        if (tmp == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        vm->stack = tmp;
        vm->stack_cap = new_cap;
    }
    vm->stack[vm->sp++] = val;
    return true;
}

static bool vm_pop_any(VmState *vm, const Frame *fr, Value *out,
                       TrapCode *trap) {
    if (vm->sp <= fr->base) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    vm->sp--;
    if (out != NULL) {
        *out = vm->stack[vm->sp];
    }
    return true;
}

static bool vm_pop_typed(VmState *vm, const Frame *fr, Type expect,
                         Value *out, TrapCode *trap) {
    Value v;
    if (!vm_pop_any(vm, fr, &v, trap)) {
        return false;
    }
    if (v.type != expect) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    *out = v;
    return true;
}

static bool vm_write_stdout(const void *data, size_t len, TrapCode *trap) {
    if (len == 0) {
        return true;
    }
    if (data == NULL || !io_write_all(1, data, len)) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return true;
}

static bool vm_print_i64(int64_t v, TrapCode *trap) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId64, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_write_stdout(buf, (size_t)n, trap);
}

static bool vm_print_i32(int32_t v, TrapCode *trap) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId32, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_write_stdout(buf, (size_t)n, trap);
}

static bool vm_print_u32(uint32_t v, TrapCode *trap) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRIu32, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_write_stdout(buf, (size_t)n, trap);
}

static bool vm_print_u64(uint64_t v, TrapCode *trap) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRIu64, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_write_stdout(buf, (size_t)n, trap);
}

static bool vm_do_builtin(VmState *vm, const Frame *fr, uint32_t bid,
                          TrapCode *trap) {
    const BuiltinSig *sig;
    Value arg;
    if (bid >= (uint32_t)BI_COUNT) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    sig = &SEMA_BUILTINS[bid];
    memset(&arg, 0, sizeof(arg));
    if (sig->has_param) {
        if (!vm_pop_typed(vm, fr, sig->param_type, &arg, trap)) {
            return false;
        }
    }
    switch ((BuiltinId)bid) {
    case BI_PRINT_I32:
        return vm_print_i32(arg.v.i32, trap);
    case BI_PRINT_I64:
        return vm_print_i64(arg.v.i64, trap);
    case BI_PRINT_U32:
        return vm_print_u32(arg.v.u32, trap);
    case BI_PRINT_U64:
        return vm_print_u64(arg.v.u64, trap);
    case BI_PRINT_STR:
        return vm_write_stdout(arg.v.str.data, arg.v.str.len, trap);
    case BI_PRINT_BOOL:
        if (arg.v.b) {
            return vm_write_stdout("true", 4, trap);
        }
        return vm_write_stdout("false", 5, trap);
    case BI_PRINT_NL:
        return vm_write_stdout("\n", 1, trap);
    case BI_COUNT:
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
}

static bool vm_arith_signed32(VmState *vm, const Frame *fr, BcOp op,
                              TrapCode *trap) {
    Value lv;
    Value rv;
    int32_t a;
    int32_t b;
    int32_t res = 0;
    if (!vm_pop_typed(vm, fr, TY_I32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_I32, &lv, trap)) {
        return false;
    }
    a = lv.v.i32;
    b = rv.v.i32;
    switch (op) {
    case BC_ADD_I32: {
        int64_t r = (int64_t)a + (int64_t)b;
        if (r < INT32_MIN || r > INT32_MAX) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = (int32_t)r;
        break;
    }
    case BC_SUB_I32: {
        int64_t r = (int64_t)a - (int64_t)b;
        if (r < INT32_MIN || r > INT32_MAX) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = (int32_t)r;
        break;
    }
    case BC_MUL_I32: {
        int64_t r = (int64_t)a * (int64_t)b;
        if (r < INT32_MIN || r > INT32_MAX) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = (int32_t)r;
        break;
    }
    case BC_DIV_I32:
        if (b == 0) {
            *trap = VM_TRAP_R0001_DIV;
            return false;
        }
        if (a == INT32_MIN && b == -1) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a / b;
        break;
    case BC_MOD_I32:
        if (b == 0) {
            *trap = VM_TRAP_R0001_MOD;
            return false;
        }
        if (a == INT32_MIN && b == -1) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a % b;
        break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_i32(res), trap);
}

static bool vm_arith_signed64(VmState *vm, const Frame *fr, BcOp op,
                              TrapCode *trap) {
    Value lv;
    Value rv;
    int64_t a;
    int64_t b;
    int64_t res = 0;
    if (!vm_pop_typed(vm, fr, TY_I64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_I64, &lv, trap)) {
        return false;
    }
    a = lv.v.i64;
    b = rv.v.i64;
    switch (op) {
    case BC_ADD_I64:
        if (__builtin_add_overflow(a, b, &res)) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        break;
    case BC_SUB_I64:
        if (__builtin_sub_overflow(a, b, &res)) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        break;
    case BC_MUL_I64:
        if (__builtin_mul_overflow(a, b, &res)) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        break;
    case BC_DIV_I64:
        if (b == 0) {
            *trap = VM_TRAP_R0001_DIV;
            return false;
        }
        if (a == INT64_MIN && b == -1) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a / b;
        break;
    case BC_MOD_I64:
        if (b == 0) {
            *trap = VM_TRAP_R0001_MOD;
            return false;
        }
        if (a == INT64_MIN && b == -1) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a % b;
        break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_i64(res), trap);
}

static bool vm_arith_unsigned32(VmState *vm, const Frame *fr, BcOp op,
                                TrapCode *trap) {
    Value lv;
    Value rv;
    uint32_t a;
    uint32_t b;
    uint32_t res = 0;
    if (!vm_pop_typed(vm, fr, TY_U32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_U32, &lv, trap)) {
        return false;
    }
    a = lv.v.u32;
    b = rv.v.u32;
    switch (op) {
    case BC_ADD_U32:
        res = (uint32_t)(a + b);
        break;
    case BC_SUB_U32:
        res = (uint32_t)(a - b);
        break;
    case BC_MUL_U32:
        res = (uint32_t)(a * b);
        break;
    case BC_DIV_U32:
        if (b == 0) {
            *trap = VM_TRAP_R0001_DIV;
            return false;
        }
        res = a / b;
        break;
    case BC_MOD_U32:
        if (b == 0) {
            *trap = VM_TRAP_R0001_MOD;
            return false;
        }
        res = a % b;
        break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_u32(res), trap);
}

static bool vm_arith_unsigned64(VmState *vm, const Frame *fr, BcOp op,
                                TrapCode *trap) {
    Value lv;
    Value rv;
    uint64_t a;
    uint64_t b;
    uint64_t res = 0;
    if (!vm_pop_typed(vm, fr, TY_U64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_U64, &lv, trap)) {
        return false;
    }
    a = lv.v.u64;
    b = rv.v.u64;
    switch (op) {
    case BC_ADD_U64:
        res = a + b;
        break;
    case BC_SUB_U64:
        res = a - b;
        break;
    case BC_MUL_U64:
        res = a * b;
        break;
    case BC_DIV_U64:
        if (b == 0) {
            *trap = VM_TRAP_R0001_DIV;
            return false;
        }
        res = a / b;
        break;
    case BC_MOD_U64:
        if (b == 0) {
            *trap = VM_TRAP_R0001_MOD;
            return false;
        }
        res = a % b;
        break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_u64(res), trap);
}

static bool vm_cmp_signed32(VmState *vm, const Frame *fr, BcOp op,
                            TrapCode *trap) {
    Value lv;
    Value rv;
    bool res = false;
    if (!vm_pop_typed(vm, fr, TY_I32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_I32, &lv, trap)) {
        return false;
    }
    switch (op) {
    case BC_EQ_I32: res = lv.v.i32 == rv.v.i32; break;
    case BC_NE_I32: res = lv.v.i32 != rv.v.i32; break;
    case BC_LT_I32: res = lv.v.i32 < rv.v.i32; break;
    case BC_LE_I32: res = lv.v.i32 <= rv.v.i32; break;
    case BC_GT_I32: res = lv.v.i32 > rv.v.i32; break;
    case BC_GE_I32: res = lv.v.i32 >= rv.v.i32; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_cmp_signed64(VmState *vm, const Frame *fr, BcOp op,
                            TrapCode *trap) {
    Value lv;
    Value rv;
    bool res = false;
    if (!vm_pop_typed(vm, fr, TY_I64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_I64, &lv, trap)) {
        return false;
    }
    switch (op) {
    case BC_EQ_I64: res = lv.v.i64 == rv.v.i64; break;
    case BC_NE_I64: res = lv.v.i64 != rv.v.i64; break;
    case BC_LT_I64: res = lv.v.i64 < rv.v.i64; break;
    case BC_LE_I64: res = lv.v.i64 <= rv.v.i64; break;
    case BC_GT_I64: res = lv.v.i64 > rv.v.i64; break;
    case BC_GE_I64: res = lv.v.i64 >= rv.v.i64; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_cmp_unsigned32(VmState *vm, const Frame *fr, BcOp op,
                              TrapCode *trap) {
    Value lv;
    Value rv;
    bool res = false;
    if (!vm_pop_typed(vm, fr, TY_U32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_U32, &lv, trap)) {
        return false;
    }
    switch (op) {
    case BC_EQ_U32: res = lv.v.u32 == rv.v.u32; break;
    case BC_NE_U32: res = lv.v.u32 != rv.v.u32; break;
    case BC_LT_U32: res = lv.v.u32 < rv.v.u32; break;
    case BC_LE_U32: res = lv.v.u32 <= rv.v.u32; break;
    case BC_GT_U32: res = lv.v.u32 > rv.v.u32; break;
    case BC_GE_U32: res = lv.v.u32 >= rv.v.u32; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_cmp_unsigned64(VmState *vm, const Frame *fr, BcOp op,
                              TrapCode *trap) {
    Value lv;
    Value rv;
    bool res = false;
    if (!vm_pop_typed(vm, fr, TY_U64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_U64, &lv, trap)) {
        return false;
    }
    switch (op) {
    case BC_EQ_U64: res = lv.v.u64 == rv.v.u64; break;
    case BC_NE_U64: res = lv.v.u64 != rv.v.u64; break;
    case BC_LT_U64: res = lv.v.u64 < rv.v.u64; break;
    case BC_LE_U64: res = lv.v.u64 <= rv.v.u64; break;
    case BC_GT_U64: res = lv.v.u64 > rv.v.u64; break;
    case BC_GE_U64: res = lv.v.u64 >= rv.v.u64; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_cmp_bool(VmState *vm, const Frame *fr, BcOp op,
                        TrapCode *trap) {
    Value lv;
    Value rv;
    bool res;
    if (!vm_pop_typed(vm, fr, TY_BOOL, &rv, trap) ||
        !vm_pop_typed(vm, fr, TY_BOOL, &lv, trap)) {
        return false;
    }
    if (op == BC_EQ_BOOL) {
        res = (lv.v.b == rv.v.b);
    } else if (op == BC_NE_BOOL) {
        res = (lv.v.b != rv.v.b);
    } else {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_neg_signed32(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    int32_t a;
    if (!vm_pop_typed(vm, fr, TY_I32, &v, trap)) {
        return false;
    }
    a = v.v.i32;
    if (a == INT32_MIN) {
        *trap = VM_TRAP_R0002;
        return false;
    }
    return vm_push(vm, make_i32(-a), trap);
}

static bool vm_neg_signed64(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    int64_t a;
    if (!vm_pop_typed(vm, fr, TY_I64, &v, trap)) {
        return false;
    }
    a = v.v.i64;
    if (a == INT64_MIN) {
        *trap = VM_TRAP_R0002;
        return false;
    }
    return vm_push(vm, make_i64(-a), trap);
}

static bool vm_not_bool(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TY_BOOL, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_bool(!v.v.b), trap);
}

VmResult vm_run(const BcModule *module) {
    VmState vm;
    VmResult result;
    TrapCode trap = VM_TRAP_NONE;
    size_t i;

    memset(&vm, 0, sizeof(vm));
    memset(&result, 0, sizeof(result));
    vm.mod = module;
    if (module == NULL || module->nfuncs == 0 || module->funcs == NULL ||
        module->main_index >= module->nfuncs) {
        trap = VM_TRAP_R0000;
        goto finish;
    }
    vm.frames = (Frame *)calloc(VM_MAX_CALL_DEPTH, sizeof(Frame));
    vm.stack = (Value *)calloc(VM_INITIAL_STACK, sizeof(Value));
    if (vm.frames == NULL || vm.stack == NULL) {
        trap = VM_TRAP_R0000;
        goto finish;
    }
    vm.stack_cap = VM_INITIAL_STACK;
    {
        const BcFunction *main_fn = &module->funcs[module->main_index];
        Value *locals = NULL;
        if (main_fn->local_count > 0) {
            size_t bytes = 0;
            if (util_mul_overflow((size_t)main_fn->local_count,
                                  sizeof(Value), &bytes)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            locals = (Value *)calloc(1, bytes);
            if (locals == NULL) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            for (i = 0; i < (size_t)main_fn->local_count; i++) {
                locals[i].type = main_fn->local_types[i];
            }
        }
        vm.frames[0].func_idx = module->main_index;
        vm.frames[0].pc = 0;
        vm.frames[0].base = 0;
        vm.frames[0].locals = locals;
        vm.frames[0].local_count = main_fn->local_count;
        vm.depth = 1;
    }

    for (;;) {
        Frame *fr;
        const BcFunction *fn;
        uint32_t pc;
        BcInstr ins;
        BcOp op;
        Value val;

        if (vm.depth == 0) {
            trap = VM_TRAP_R0000;
            goto finish;
        }
        fr = &vm.frames[vm.depth - 1u];
        if (fr->func_idx >= module->nfuncs) {
            trap = VM_TRAP_R0000;
            goto finish;
        }
        fn = &module->funcs[fr->func_idx];
        if (fr->pc >= fn->code_len) {
            trap = VM_TRAP_R0000;
            goto finish;
        }
        pc = fr->pc;
        fr->pc = pc + 1u;
        ins = fn->code[pc];
        op = (BcOp)ins.op;

        switch (op) {
        case BC_NOP:
            break;
        case BC_PUSH_I32: {
            int64_t s = bits_to_i64(ins.imm);
            if (s < INT32_MIN || s > INT32_MAX) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_i32((int32_t)s), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_PUSH_I64:
            if (!vm_push(&vm, make_i64(bits_to_i64(ins.imm)), &trap)) {
                goto finish;
            }
            break;
        case BC_PUSH_U32:
            if (ins.imm > UINT32_MAX) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_u32((uint32_t)ins.imm), &trap)) {
                goto finish;
            }
            break;
        case BC_PUSH_U64:
            if (!vm_push(&vm, make_u64(ins.imm), &trap)) {
                goto finish;
            }
            break;
        case BC_PUSH_BOOL:
            if (ins.imm > 1u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_bool(ins.imm != 0), &trap)) {
                goto finish;
            }
            break;
        case BC_PUSH_STR:
            if (ins.operand >= module->nstrings ||
                module->strings == NULL) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_str(module->strings[ins.operand].data,
                                       module->strings[ins.operand].len),
                         &trap)) {
                goto finish;
            }
            break;
        case BC_LOAD:
            if (ins.operand >= fr->local_count || fr->locals == NULL) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, fr->locals[ins.operand], &trap)) {
                goto finish;
            }
            break;
        case BC_STORE:
            if (ins.operand >= fr->local_count || fr->locals == NULL ||
                ins.operand >= fn->local_count) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, fn->local_types[ins.operand], &val,
                              &trap)) {
                goto finish;
            }
            fr->locals[ins.operand] = val;
            break;
        case BC_POP:
            if (!vm_pop_any(&vm, fr, NULL, &trap)) {
                goto finish;
            }
            break;
        case BC_NEG_I32:
            if (!vm_neg_signed32(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_NEG_I64:
            if (!vm_neg_signed64(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_NOT_BOOL:
            if (!vm_not_bool(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_I32:
        case BC_SUB_I32:
        case BC_MUL_I32:
        case BC_DIV_I32:
        case BC_MOD_I32:
            if (!vm_arith_signed32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_I64:
        case BC_SUB_I64:
        case BC_MUL_I64:
        case BC_DIV_I64:
        case BC_MOD_I64:
            if (!vm_arith_signed64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_U32:
        case BC_SUB_U32:
        case BC_MUL_U32:
        case BC_DIV_U32:
        case BC_MOD_U32:
            if (!vm_arith_unsigned32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_U64:
        case BC_SUB_U64:
        case BC_MUL_U64:
        case BC_DIV_U64:
        case BC_MOD_U64:
            if (!vm_arith_unsigned64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_I32:
        case BC_NE_I32:
        case BC_LT_I32:
        case BC_LE_I32:
        case BC_GT_I32:
        case BC_GE_I32:
            if (!vm_cmp_signed32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_I64:
        case BC_NE_I64:
        case BC_LT_I64:
        case BC_LE_I64:
        case BC_GT_I64:
        case BC_GE_I64:
            if (!vm_cmp_signed64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_U32:
        case BC_NE_U32:
        case BC_LT_U32:
        case BC_LE_U32:
        case BC_GT_U32:
        case BC_GE_U32:
            if (!vm_cmp_unsigned32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_U64:
        case BC_NE_U64:
        case BC_LT_U64:
        case BC_LE_U64:
        case BC_GT_U64:
        case BC_GE_U64:
            if (!vm_cmp_unsigned64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_BOOL:
        case BC_NE_BOOL:
            if (!vm_cmp_bool(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_JMP:
            if (ins.operand >= fn->code_len) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            fr->pc = ins.operand;
            break;
        case BC_JMP_IF_FALSE:
        case BC_JMP_IF_TRUE:
            if (!vm_pop_typed(&vm, fr, TY_BOOL, &val, &trap)) {
                goto finish;
            }
            if (ins.operand >= fn->code_len) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if ((op == BC_JMP_IF_FALSE && !val.v.b) ||
                (op == BC_JMP_IF_TRUE && val.v.b)) {
                fr->pc = ins.operand;
            }
            break;
        case BC_CALL: {
            const BcFunction *callee;
            uint32_t nparams;
            size_t loc_count;
            Value *locals = NULL;
            size_t k;
            Frame *nf;
            if (ins.operand >= module->nfuncs) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (vm.depth >= (size_t)VM_MAX_CALL_DEPTH) {
                trap = VM_TRAP_R0003;
                goto finish;
            }
            callee = &module->funcs[ins.operand];
            nparams = callee->nparams;
            if (nparams > callee->local_count ||
                vm.sp < fr->base ||
                (size_t)nparams > vm.sp - fr->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            loc_count = (size_t)callee->local_count;
            if (loc_count > 0) {
                size_t bytes = 0;
                if (callee->local_types == NULL ||
                    util_mul_overflow(loc_count, sizeof(Value), &bytes)) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                locals = (Value *)calloc(1, bytes);
                if (locals == NULL) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                for (k = 0; k < loc_count; k++) {
                    locals[k].type = callee->local_types[k];
                }
            }
            for (k = 0; k < (size_t)nparams; k++) {
                locals[k] = vm.stack[vm.sp - (size_t)nparams + k];
            }
            vm.sp -= (size_t)nparams;
            nf = &vm.frames[vm.depth];
            nf->func_idx = ins.operand;
            nf->pc = 0;
            nf->base = vm.sp;
            nf->locals = locals;
            nf->local_count = callee->local_count;
            vm.depth++;
            break;
        }
        case BC_CALL_BUILTIN:
            if (!vm_do_builtin(&vm, fr, ins.operand, &trap)) {
                goto finish;
            }
            break;
        case BC_RETURN_VALUE:
        case BC_RETURN_VOID: {
            bool has_value = (op == BC_RETURN_VALUE);
            Value rv;
            Value *locals;
            memset(&rv, 0, sizeof(rv));
            if (has_value) {
                if (fn->ret_type == TY_VOID ||
                    !vm_pop_typed(&vm, fr, fn->ret_type, &rv, &trap)) {
                    if (trap == VM_TRAP_NONE) {
                        trap = VM_TRAP_R0000;
                    }
                    goto finish;
                }
            } else if (fn->ret_type != TY_VOID) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (vm.sp != fr->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            locals = fr->locals;
            fr->locals = NULL;
            free(locals);
            vm.depth--;
            if (vm.depth == 0) {
                if (!has_value || rv.type != TY_I32) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                result.trapped = false;
                result.exit_value = rv.v.i32;
                goto finish;
            }
            if (has_value) {
                if (!vm_push(&vm, rv, &trap)) {
                    goto finish;
                }
            }
            break;
        }
        case BC_TRAP_INTERNAL:
            trap = VM_TRAP_R0000;
            goto finish;
        case BC_OP_COUNT:
        default:
            trap = VM_TRAP_R0000;
            goto finish;
        }
    }

finish:
    for (i = 0; i < vm.depth; i++) {
        free(vm.frames[i].locals);
    }
    free(vm.frames);
    free(vm.stack);
    if (trap != VM_TRAP_NONE) {
        const char *line = vm_trap_line(trap);
        fflush(stdout);
        (void)io_write_all(2, line, strlen(line));
        (void)io_write_all(2, "\n", 1);
        result.trapped = true;
        result.trap = trap;
        result.exit_value = 0;
        return result;
    }
    result.trapped = false;
    result.trap = VM_TRAP_NONE;
    return result;
}
