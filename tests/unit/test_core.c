#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/arena.h"
#include "common/util.h"
#include "ir/bytecode.h"
#include "vm/vm.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static uint64_t i64_bits(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static void set_ins(BcInstr *ins, BcOp op, uint32_t operand, uint64_t imm) {
    memset(ins, 0, sizeof(*ins));
    ins->op = (uint8_t)op;
    ins->operand = operand;
    ins->imm = imm;
}

static void test_arena_and_bounds(void) {
    Arena a;
    uint64_t *p;
    uint64_t *q;
    size_t out = 0;
    arena_init(&a);
    p = (uint64_t *)arena_alloc(&a, sizeof(uint64_t) * 4u);
    CHECK(p != NULL);
    CHECK(((uintptr_t)p % alignof(max_align_t)) == 0);
    CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0);
    p[0] = 11;
    p[1] = 22;
    p[2] = 33;
    p[3] = 44;
    q = (uint64_t *)arena_grow(&a, p, 4, 8, sizeof(uint64_t));
    CHECK(q != NULL);
    CHECK(q[0] == 11 && q[1] == 22 && q[2] == 33 && q[3] == 44);
    CHECK(q[4] == 0 && q[7] == 0);
    CHECK(arena_alloc(&a, 0) != NULL);
    arena_destroy(&a);
    CHECK(a.head == NULL);

    CHECK(util_add_overflow(SIZE_MAX, 1u, &out));
    CHECK(!util_add_overflow(1u, 2u, &out));
    CHECK(out == 3u);
    CHECK(util_mul_overflow(SIZE_MAX, 2u, &out));
    CHECK(!util_mul_overflow(0u, SIZE_MAX, &out));
    CHECK(out == 0u);
}

static void init_builtin_types(BcModule *m) {
    uint32_t i;
    m->ntypes = 7;
    m->types = (BcTypeDef *)calloc(7, sizeof(BcTypeDef));
    CHECK(m->types != NULL);
    for (i = 0; i < 7; i++) {
        m->types[i].kind = i;
    }
}

static BcModule make_minimal_module(int32_t value) {
    BcModule m;
    BcFunction *fn;
    bc_module_init(&m);
    init_builtin_types(&m);
    m.main_index = 0;
    m.nfuncs = 1;
    m.funcs = (BcFunction *)calloc(1, sizeof(BcFunction));
    fn = &m.funcs[0];
    fn->nparams = 0;
    fn->local_count = 0;
    fn->ret_type = TID_I32;
    fn->code_len = 2;
    fn->code = (BcInstr *)calloc(2, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits((int64_t)value));
    set_ins(&fn->code[1], BC_RETURN_VALUE, 0, 0);
    return m;
}

static void destroy_heap_module(BcModule *m) {
    bc_module_destroy(m);
}

static void test_bytecode_roundtrip(void) {
    BcModule m = make_minimal_module(42);
    BcModule decoded;
    BcBuffer buf;
    const char *err = NULL;
    VmResult vr;

    CHECK(bc_verify(&m, &err));
    CHECK(bc_encode(&m, &buf, &err));
    CHECK(buf.len > BC_HEADER_SIZE);
    CHECK(bc_decode(buf.data, buf.len, &decoded, &err));
    CHECK(bc_verify(&decoded, &err));
    CHECK(decoded.nfuncs == 1);
    CHECK(decoded.funcs[0].code_len == 2);
    CHECK(decoded.funcs[0].code[0].op == BC_PUSH_I32);
    CHECK(decoded.funcs[0].code[1].op == BC_RETURN_VALUE);
    vr = vm_run(&decoded);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == 42);

    bc_module_destroy(&decoded);
    bc_buffer_free(&buf);
    destroy_heap_module(&m);
}

static void test_verifier_rejects(void) {
    const char *err = NULL;
    BcModule m;

    /* Unknown opcode. */
    m = make_minimal_module(1);
    m.funcs[0].code[0].op = 250;
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* Stack underflow. */
    m = make_minimal_module(1);
    set_ins(&m.funcs[0].code[0], BC_ADD_I32, 0, 0);
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* Operand type mismatch. */
    m = make_minimal_module(1);
    m.funcs[0].code = (BcInstr *)realloc(
        m.funcs[0].code, 3u * sizeof(BcInstr));
    m.funcs[0].code_len = 3;
    set_ins(&m.funcs[0].code[0], BC_PUSH_BOOL, 0, 1);
    set_ins(&m.funcs[0].code[1], BC_NEG_I32, 0, 0);
    set_ins(&m.funcs[0].code[2], BC_RETURN_VALUE, 0, 0);
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* Jump target out of range. */
    m = make_minimal_module(1);
    set_ins(&m.funcs[0].code[0], BC_JMP, 99, 0);
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* Function does not end with a terminator. */
    m = make_minimal_module(1);
    m.funcs[0].code_len = 1;
    set_ins(&m.funcs[0].code[0], BC_NOP, 0, 0);
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* Return with values left on the stack. */
    m = make_minimal_module(1);
    m.funcs[0].code = (BcInstr *)realloc(
        m.funcs[0].code, 3u * sizeof(BcInstr));
    m.funcs[0].code_len = 3;
    set_ins(&m.funcs[0].code[0], BC_PUSH_I32, 0, i64_bits(1));
    set_ins(&m.funcs[0].code[1], BC_PUSH_I32, 0, i64_bits(2));
    set_ins(&m.funcs[0].code[2], BC_RETURN_VALUE, 0, 0);
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* String reference with empty string pool. */
    m = make_minimal_module(1);
    set_ins(&m.funcs[0].code[0], BC_PUSH_STR, 0, 0);
    m.funcs[0].code = (BcInstr *)realloc(
        m.funcs[0].code, 3u * sizeof(BcInstr));
    m.funcs[0].code_len = 3;
    set_ins(&m.funcs[0].code[0], BC_PUSH_STR, 0, 0);
    set_ins(&m.funcs[0].code[1], BC_POP, 0, 0);
    set_ins(&m.funcs[0].code[2], BC_RETURN_VOID, 0, 0);
    m.funcs[0].ret_type = TID_VOID;
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);

    /* Invalid local slot. */
    m = make_minimal_module(1);
    set_ins(&m.funcs[0].code[0], BC_LOAD, 0, 0);
    CHECK(!bc_verify(&m, &err));
    destroy_heap_module(&m);
}

static void test_decoder_rejects(void) {
    BcModule m = make_minimal_module(7);
    BcModule decoded;
    BcBuffer buf;
    const char *err = NULL;
    uint8_t *copy;

    CHECK(bc_encode(&m, &buf, &err));

    CHECK(!bc_decode(buf.data, 4, &decoded, &err));

    copy = (uint8_t *)malloc(buf.len);
    CHECK(copy != NULL);
    memcpy(copy, buf.data, buf.len);
    copy[0] = (uint8_t)'X';
    CHECK(!bc_decode(copy, buf.len, &decoded, &err));
    memcpy(copy, buf.data, buf.len);

    copy[4] ^= 0xFFu;
    CHECK(!bc_decode(copy, buf.len, &decoded, &err));

    CHECK(!bc_decode(buf.data, buf.len - 1u, &decoded, &err));

    {
        uint8_t *extra = (uint8_t *)malloc(buf.len + 1u);
        CHECK(extra != NULL);
        memcpy(extra, buf.data, buf.len);
        extra[buf.len] = 0;
        CHECK(!bc_decode(extra, buf.len + 1u, &decoded, &err));
        free(extra);
    }

    free(copy);
    bc_buffer_free(&buf);
    destroy_heap_module(&m);

    {
        uint8_t header[BC_HEADER_SIZE];
        static const uint8_t magic[4] = {'A', 'G', 'R', 'M'};
        memset(header, 0, sizeof(header));
        memcpy(header, magic, 4);
        header[4] = 1;
        header[8] = 0xFF;
        header[9] = 0xFF;
        header[10] = 0xFF;
        header[11] = 0xFF;
        CHECK(!bc_decode(header, sizeof(header), &decoded, &err));
    }
}

static void test_m1_cast_and_ref(void) {
    BcModule m = make_minimal_module(0);
    BcModule decoded;
    BcBuffer buf;
    const char *err = NULL;
    VmResult vr;
    BcFunction *fn = &m.funcs[0];

    /* push_i32 -1; cast u32; cast i32; return_value */
    free(fn->code);
    fn->code_len = 4;
    fn->code = (BcInstr *)calloc(4, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(-1));
    set_ins(&fn->code[1], BC_CAST, TID_U32, 0);
    set_ins(&fn->code[2], BC_CAST, TID_I32, 0);
    set_ins(&fn->code[3], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));
    CHECK(bc_encode(&m, &buf, &err));
    CHECK(bc_decode(buf.data, buf.len, &decoded, &err));
    CHECK(bc_verify(&decoded, &err));
    vr = vm_run(&decoded);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == -1);
    bc_module_destroy(&decoded);
    bc_buffer_free(&buf);
    bc_module_destroy(&m);

    /* local i32; store 5; make_ref shared; deref_load; return */
    m = make_minimal_module(0);
    fn = &m.funcs[0];
    m.ntypes = 8;
    m.types = (BcTypeDef *)realloc(m.types, 8 * sizeof(BcTypeDef));
    CHECK(m.types != NULL);
    memset(&m.types[7], 0, sizeof(BcTypeDef));
    m.types[7].kind = (uint32_t)TY_REF_SHARED;
    m.types[7].base = TID_I32;
    fn->local_count = 1;
    fn->local_types = (TypeId *)calloc(1, sizeof(TypeId));
    fn->local_types[0] = TID_I32;
    free(fn->code);
    fn->code_len = 5;
    fn->code = (BcInstr *)calloc(5, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(5));
    set_ins(&fn->code[1], BC_STORE, 0, 0);
    set_ins(&fn->code[2], BC_MAKE_REF, 0, 0);
    set_ins(&fn->code[3], BC_DEREF_LOAD, 0, 0);
    set_ins(&fn->code[4], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == 5);
    bc_module_destroy(&m);
}

static void test_m1_struct_and_enum(void) {
    BcModule m = make_minimal_module(0);
    const char *err = NULL;
    VmResult vr;
    BcFunction *fn = &m.funcs[0];

    /* struct S { i32 a; i32 b; }: push 3; push 4; struct_new; field_get a */
    m.ntypes = 8;
    m.types = (BcTypeDef *)realloc(m.types, 8 * sizeof(BcTypeDef));
    CHECK(m.types != NULL);
    memset(&m.types[7], 0, sizeof(BcTypeDef));
    m.types[7].kind = (uint32_t)TY_STRUCT;
    m.types[7].nfields = 2;
    m.types[7].field_types = (TypeId *)calloc(2, sizeof(TypeId));
    m.types[7].field_types[0] = TID_I32;
    m.types[7].field_types[1] = TID_I32;
    free(fn->code);
    fn->code_len = 5;
    fn->code = (BcInstr *)calloc(5, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(3));
    set_ins(&fn->code[1], BC_PUSH_I32, 0, i64_bits(4));
    set_ins(&fn->code[2], BC_STRUCT_NEW, 7, 0);
    set_ins(&fn->code[3], BC_FIELD_GET, 7, 0);
    set_ins(&fn->code[4], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == 3);
    set_ins(&fn->code[3], BC_FIELD_GET, 7, 2);
    CHECK(!bc_verify(&m, &err));
    bc_module_destroy(&m);

    /* enum E { V(i32) }: push 7; enum_new; enum_payload; return */
    m = make_minimal_module(0);
    fn = &m.funcs[0];
    m.ntypes = 8;
    m.types = (BcTypeDef *)realloc(m.types, 8 * sizeof(BcTypeDef));
    CHECK(m.types != NULL);
    memset(&m.types[7], 0, sizeof(BcTypeDef));
    m.types[7].kind = (uint32_t)TY_ENUM;
    m.types[7].nvariants = 1;
    m.types[7].variants = (BcVariantDef *)calloc(1, sizeof(BcVariantDef));
    m.types[7].variants[0].nfields = 1;
    m.types[7].variants[0].field_types =
        (TypeId *)calloc(1, sizeof(TypeId));
    m.types[7].variants[0].field_types[0] = TID_I32;
    free(fn->code);
    fn->code_len = 4;
    fn->code = (BcInstr *)calloc(4, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(7));
    set_ins(&fn->code[1], BC_ENUM_NEW, 7, ((uint64_t)1 << 32) | 0);
    set_ins(&fn->code[2], BC_ENUM_PAYLOAD, 7, 0);
    set_ins(&fn->code[3], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == 7);
    bc_module_destroy(&m);
}

int main(void) {
    test_arena_and_bounds();
    test_bytecode_roundtrip();
    test_verifier_rejects();
    test_decoder_rejects();
    test_m1_cast_and_ref();
    test_m1_struct_and_enum();
    if (failures != 0) {
        fprintf(stderr, "%d unit check(s) failed\n", failures);
        return 1;
    }
    printf("%d unit checks passed\n", checks);
    return 0;
}
