#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen/emit_c.h"
#include "codegen/emit_native.h"
#include "codegen/llvm.h"
#include "codegen/native_arm64.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/float.h"
#include "common/format.h"
#include "common/source.h"
#include "common/util.h"
#include "ir/bytecode.h"
#include "ir/cfg.h"
#include "driver/frontend.h"
#include "ir/layout.h"
#include "ir/lower.h"
#include "ir/optimize.h"
#include "ir/proof.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "runtime/rt.h"
#include "sema/sema.h"
#include "verify/verify.h"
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
    if (p == NULL) return;
    CHECK(((uintptr_t)p % AEGIR_ALIGNOF(max_align_t)) == 0);
    CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0);
    p[0] = 11;
    p[1] = 22;
    p[2] = 33;
    p[3] = 44;
    q = (uint64_t *)arena_grow(&a, p, 4, 8, sizeof(uint64_t));
    CHECK(q != NULL);
    if (q == NULL) return;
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
    m->ntypes = AEGIR_BUILTIN_TYPE_COUNT;
    m->types = (BcTypeDef *)calloc(AEGIR_BUILTIN_TYPE_COUNT,
                                   sizeof(BcTypeDef));
    CHECK(m->types != NULL);
    for (i = 0; i < AEGIR_BUILTIN_TYPE_COUNT; i++) {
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
    fn->name = (uint8_t *)malloc(4);
    CHECK(fn->name != NULL);
    memcpy(fn->name, "main", 4);
    fn->name_len = 4;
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
    m.ntypes = AEGIR_BUILTIN_TYPE_COUNT + 1u;
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (AEGIR_BUILTIN_TYPE_COUNT + 1u) * sizeof(BcTypeDef));
    CHECK(m.types != NULL);
    memset(&m.types[AEGIR_BUILTIN_TYPE_COUNT], 0, sizeof(BcTypeDef));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].kind = (uint32_t)TY_REF_SHARED;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].base = TID_I32;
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
    m.ntypes = AEGIR_BUILTIN_TYPE_COUNT + 1u;
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (AEGIR_BUILTIN_TYPE_COUNT + 1u) * sizeof(BcTypeDef));
    CHECK(m.types != NULL);
    memset(&m.types[AEGIR_BUILTIN_TYPE_COUNT], 0, sizeof(BcTypeDef));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].kind = (uint32_t)TY_STRUCT;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].nfields = 2;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types =
        (TypeId *)calloc(2, sizeof(TypeId));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types[0] = TID_I32;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types[1] = TID_I32;
    free(fn->code);
    fn->code_len = 5;
    fn->code = (BcInstr *)calloc(5, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(3));
    set_ins(&fn->code[1], BC_PUSH_I32, 0, i64_bits(4));
    set_ins(&fn->code[2], BC_STRUCT_NEW, AEGIR_BUILTIN_TYPE_COUNT, 0);
    set_ins(&fn->code[3], BC_FIELD_GET, AEGIR_BUILTIN_TYPE_COUNT, 0);
    set_ins(&fn->code[4], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == 3);
    set_ins(&fn->code[3], BC_FIELD_GET, AEGIR_BUILTIN_TYPE_COUNT, 2);
    CHECK(!bc_verify(&m, &err));
    bc_module_destroy(&m);

    /* enum E { V(i32) }: push 7; enum_new; enum_payload; return */
    m = make_minimal_module(0);
    fn = &m.funcs[0];
    m.ntypes = AEGIR_BUILTIN_TYPE_COUNT + 1u;
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (AEGIR_BUILTIN_TYPE_COUNT + 1u) * sizeof(BcTypeDef));
    CHECK(m.types != NULL);
    memset(&m.types[AEGIR_BUILTIN_TYPE_COUNT], 0, sizeof(BcTypeDef));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].kind = (uint32_t)TY_ENUM;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].nvariants = 1;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].variants =
        (BcVariantDef *)calloc(1, sizeof(BcVariantDef));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].variants[0].nfields = 1;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].variants[0].field_types =
        (TypeId *)calloc(1, sizeof(TypeId));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].variants[0].field_types[0] = TID_I32;
    free(fn->code);
    fn->code_len = 4;
    fn->code = (BcInstr *)calloc(4, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(7));
    set_ins(&fn->code[1], BC_ENUM_NEW, AEGIR_BUILTIN_TYPE_COUNT,
            ((uint64_t)1 << 32) | 0);
    set_ins(&fn->code[2], BC_ENUM_PAYLOAD, AEGIR_BUILTIN_TYPE_COUNT, 0);
    set_ins(&fn->code[3], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped);
    CHECK(vr.exit_value == 7);
    bc_module_destroy(&m);
}


typedef struct HookStats {
    int allocs;
    int frees;
} HookStats;

static void *unit_alloc(size_t size, void *ctx) {
    HookStats *hs = (HookStats *)ctx;
    hs->allocs++;
    return malloc(size == 0 ? 1 : size);
}

static void unit_free(void *ptr, void *ctx) {
    HookStats *hs = (HookStats *)ctx;
    hs->frees++;
    free(ptr);
}

static void test_runtime_helpers(void) {
    HookStats hs = {0, 0};
    void *p;
    char cbuf[4];
    uint64_t lo = 0;
    uint64_t hi = 0;
    CHECK(rt_slice_checked(0, 0, 0, &lo, &hi));
    CHECK(rt_slice_checked(1, 3, 3, &lo, &hi) && lo == 1 && hi == 3);
    CHECK(!rt_slice_checked(2, 1, 3, &lo, &hi));
    CHECK(!rt_slice_checked(0, 4, 3, &lo, &hi));
    CHECK(rt_cstr(cbuf, sizeof(cbuf), (const uint8_t *)"abc", 3));
    CHECK(cbuf[0] == 'a' && cbuf[2] == 'c' && cbuf[3] == '\0');
    CHECK(!rt_cstr(cbuf, 3, (const uint8_t *)"abc", 3));
    CHECK(rt_add_i32(2, 3) == 5);
    CHECK(rt_sub_i32(2, 3) == -1);
    CHECK(rt_mul_i32(-4, 5) == -20);
    CHECK(rt_div_i32(-7, 2) == -3);
    CHECK(rt_mod_i32(-7, 2) == -1);
    CHECK(rt_neg_i32(7) == -7);
    CHECK(rt_shl_i32(3, 2) == 12);
    CHECK(rt_shr_i32(-16, 2) == -4);
    CHECK(rt_shr_i32(15, 2) == 3);
    CHECK(rt_shl_u32(1u, 31u) == UINT32_C(2147483648));
    CHECK(rt_shr_u32(UINT32_MAX, 4u) == UINT32_C(268435455));
    CHECK(rt_shl_i64(1, 40) == INT64_C(1099511627776));
    CHECK(rt_shr_i64(INT64_C(-8), 2) == -2);
    CHECK(rt_shr_u64(UINT64_MAX, 1u) == UINT64_C(9223372036854775807));
    CHECK(rt_add_i64(10, 20) == 30);
    CHECK(rt_sub_i64(10, 20) == -10);
    CHECK(rt_mul_i64(-3, 7) == -21);
    CHECK(rt_div_i64(-7, 2) == -3);
    CHECK(rt_mod_i64(-7, 2) == -1);
    CHECK(rt_neg_i64(9) == -9);
    CHECK(rt_div_u32(9, 2) == 4 && rt_mod_u32(9, 2) == 1);
    CHECK(rt_div_u64(9, 2) == 4 && rt_mod_u64(9, 2) == 1);
    CHECK(rt_bits_i32(0xFFFFFFFFu) == -1);
    CHECK(rt_bits_i64(UINT64_MAX) == -1);
    rt_set_allocator(unit_alloc, unit_free, &hs);
    p = rt_alloc(16);
    CHECK(p != NULL);
    rt_free(p);
    p = rt_calloc(4, 8);
    CHECK(p != NULL);
    rt_free(p);
    CHECK(hs.allocs == 2 && hs.frees == 2);
    CHECK(rt_calloc(SIZE_MAX, 2) == NULL);
    rt_set_allocator(NULL, NULL, NULL);
    {
        uint64_t a0 = rt_alloc_count();
        uint64_t f0 = rt_free_count();
        uint64_t b0 = rt_alloc_bytes();
        p = rt_alloc(0);
        CHECK(p != NULL);
        rt_free(p);
        CHECK(rt_alloc_count() == a0 + 1u && rt_free_count() == f0 + 1u);
        CHECK(rt_alloc_bytes() == b0 + 1u);
        p = rt_alloc(32);
        CHECK(p != NULL);
        rt_free(p);
        CHECK(rt_alloc_count() == a0 + 2u && rt_free_count() == f0 + 2u);
        CHECK(rt_alloc_bytes() == b0 + 33u);
    }
    {
        int i;
        for (i = 0; i < 1024; i++) {
            rt_frame_enter("f", "test.agr");
        }
        for (i = 0; i < 1024; i++) {
            rt_frame_leave();
        }
    }
}

static void unit_thread_fn(void *arg) {
    long *v = (long *)arg;
    *v = *v + 1;
}

static void test_runtime_concurrency(void) {
    RtChan *c = rt_chan_create(2);
    RtMutex *m;
    RtAtomic *a;
    RtThread *t;
    long counter = 0;
    int64_t out = 0;
    CHECK(rt_chan_send(c, 1));
    CHECK(rt_chan_send(c, 2));
    CHECK(rt_chan_recv(c, &out) && out == 1);
    CHECK(rt_chan_send(c, 3));
    rt_chan_close(c);
    CHECK(!rt_chan_send(c, 4));
    CHECK(rt_chan_recv(c, &out) && out == 2);
    CHECK(rt_chan_recv(c, &out) && out == 3);
    CHECK(!rt_chan_recv(c, &out));
    m = rt_mutex_create();
    rt_mutex_lock(m);
    rt_mutex_unlock(m);
    a = rt_atomic_create(10);
    CHECK(rt_atomic_load(a) == 10);
    rt_atomic_store(a, 12);
    CHECK(rt_atomic_load(a) == 12);
    CHECK(rt_atomic_add(a, 3) == 12);
    CHECK(rt_atomic_load(a) == 15);
    CHECK(rt_atomic_cas(a, 15, 20) == 15);
    CHECK(rt_atomic_cas(a, 0, 99) == 20);
    CHECK(rt_atomic_load(a) == 20);
    t = rt_thread_spawn(unit_thread_fn, &counter);
    rt_thread_join(t);
    CHECK(counter == 1);
}

typedef struct UnitTlsCtx {
    uint64_t slot;
    int64_t seen;
} UnitTlsCtx;

static void unit_tls_thread(void *p) {
    UnitTlsCtx *ctx = (UnitTlsCtx *)p;
    int64_t *v = (int64_t *)rt_tls_get(ctx->slot);
    ctx->seen = *v;
    *v = 7;
}

typedef struct UnitRawCtx {
    int ok;
} UnitRawCtx;

static void unit_raw_thread(void *p) {
    UnitRawCtx *ctx = (UnitRawCtx *)p;
    void *ptr = rt_raw_alloc(16);
    rt_ptr_atomic_store(ptr, 100);
    ctx->ok = (rt_ptr_atomic_add(ptr, 1) == 100 &&
               rt_ptr_atomic_load(ptr) == 101 &&
               rt_ptr_atomic_cas(ptr, 101, 55) == 101 &&
               rt_ptr_atomic_cas(ptr, 1, 2) == 55 &&
               rt_ptr_atomic_load(ptr) == 55);
    rt_raw_free(ptr);
}

typedef struct UnitTaskCtx {
    RtChan *chan;
    RtAtomic *sink;
} UnitTaskCtx;

static void unit_task_waiter(void *p) {
    UnitTaskCtx *ctx = (UnitTaskCtx *)p;
    int64_t v = 0;
    if (rt_chan_recv(ctx->chan, &v)) {
        rt_atomic_add(ctx->sink, v);
    }
}

static void unit_task_sender(void *p) {
    UnitTaskCtx *ctx = (UnitTaskCtx *)p;
    rt_thread_yield();
    (void)rt_chan_send(ctx->chan, 42);
}

static void test_runtime_advanced(void) {
    void *p;
    uint64_t slot;
    int64_t tmpl = 5;
    int64_t *tlsv;
    UnitTlsCtx tctx;
    RtThread *th;
    UnitRawCtx rctx;
    HookStats hs;
    rt_alloc_fn af = NULL;
    rt_free_fn ff = NULL;
    void *actx = NULL;
    int64_t now;
    int64_t dl;
    UnitTaskCtx taskctx;
    RtThread *tw;
    RtThread *ts;

    p = rt_raw_alloc(16);
    CHECK(p != NULL);
    rt_ptr_atomic_store(p, 41);
    CHECK(rt_ptr_atomic_add(p, 1) == 41);
    CHECK(rt_ptr_atomic_load(p) == 42);
    CHECK(rt_ptr_atomic_cas(p, 42, 9) == 42);
    CHECK(rt_ptr_atomic_cas(p, 0, 1) == 9);
    CHECK(rt_ptr_addr(p) != 0);
    CHECK(rt_ptr_from_addr(rt_ptr_addr(p)) == p);
    CHECK(rt_ptr_from_addr(0) == NULL);
    rt_raw_free(p);

    rctx.ok = 0;
    th = rt_thread_spawn(unit_raw_thread, &rctx);
    rt_thread_join(th);
    CHECK(rctx.ok == 1);

    slot = rt_tls_create(sizeof(int64_t), &tmpl);
    CHECK(slot != 0);
    tlsv = (int64_t *)rt_tls_get(slot);
    CHECK(tlsv != NULL && *tlsv == 5);
    *tlsv = 9;
    tctx.slot = slot;
    tctx.seen = -1;
    th = rt_thread_spawn(unit_tls_thread, &tctx);
    rt_thread_join(th);
    CHECK(tctx.seen == 5);
    tlsv = (int64_t *)rt_tls_get(slot);
    CHECK(*tlsv == 9);
    rt_tls_free(slot);

    rt_thread_allocator_reset();
    CHECK(!rt_thread_allocator_active());
    rt_thread_allocator_enable();
    CHECK(rt_thread_allocator_active());
    p = rt_alloc(16);
    CHECK(p != NULL);
    CHECK(rt_thread_alloc_count() == 1);
    CHECK(rt_thread_alloc_bytes() == 16);
    rt_free(p);
    rt_thread_allocator_reset();
    CHECK(!rt_thread_allocator_active());
    CHECK(rt_thread_alloc_count() == 0);
    rt_thread_allocator_get(&af, &ff, &actx);
    CHECK(af == NULL && ff == NULL && actx == NULL);
    hs.allocs = 0;
    hs.frees = 0;
    rt_thread_allocator_set(unit_alloc, unit_free, &hs);
    rt_thread_allocator_get(&af, &ff, &actx);
    CHECK(af == unit_alloc && ff == unit_free && actx == &hs);
    p = rt_alloc(8);
    CHECK(p != NULL && hs.allocs == 1);
    rt_free(p);
    CHECK(hs.frees == 1);
    rt_thread_allocator_reset();
    CHECK(!rt_thread_allocator_active());

    now = rt_clock_now_ms();
    CHECK(now >= 0);
    dl = rt_timer_after(5);
    CHECK(dl >= now);
    CHECK(rt_timer_remaining_ms(dl) >= 0);
    CHECK(rt_timer_wait(dl));
    CHECK(rt_timer_expired(dl));

    rt_task_set_workers(1);
    taskctx.chan = rt_chan_create(1);
    taskctx.sink = rt_atomic_create(0);
    tw = rt_task_spawn(unit_task_waiter, &taskctx);
    ts = rt_task_spawn(unit_task_sender, &taskctx);
    rt_thread_join(tw);
    rt_thread_join(ts);
    CHECK(rt_atomic_load(taskctx.sink) == 42);
}

static void test_layout(void) {
    BcModule m;
    TypeLayout tl;
    uint32_t off = 0;
    bc_module_init(&m);
    init_builtin_types(&m);
    m.ntypes = AEGIR_BUILTIN_TYPE_COUNT + 2u;
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (AEGIR_BUILTIN_TYPE_COUNT + 2u) * sizeof(BcTypeDef));
    memset(&m.types[AEGIR_BUILTIN_TYPE_COUNT], 0, sizeof(BcTypeDef));
    memset(&m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u], 0, sizeof(BcTypeDef));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].kind = (uint32_t)TY_STRUCT;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].nfields = 3;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types =
        (TypeId *)calloc(3, sizeof(TypeId));
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types[0] = TID_BOOL;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types[1] = TID_I64;
    m.types[AEGIR_BUILTIN_TYPE_COUNT].field_types[2] = TID_I32;
    CHECK(layout_type(&m, AEGIR_BUILTIN_TYPE_COUNT, &tl));
    CHECK(tl.size == 24 && tl.align == 8);
    CHECK(layout_struct_field(&m, AEGIR_BUILTIN_TYPE_COUNT, 0, &off, NULL)
          && off == 0);
    CHECK(layout_struct_field(&m, AEGIR_BUILTIN_TYPE_COUNT, 1, &off, NULL)
          && off == 8);
    CHECK(layout_struct_field(&m, AEGIR_BUILTIN_TYPE_COUNT, 2, &off, NULL)
          && off == 16);
    CHECK(layout_type(&m, TID_STR, &tl) && tl.size == 16 && tl.align == 8);
    CHECK(layout_type(&m, TID_F32, &tl) && tl.size == 4 && tl.align == 4);
    CHECK(layout_type(&m, TID_F64, &tl) && tl.size == 8 && tl.align == 8);
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].kind = (uint32_t)TY_ENUM;
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].nvariants = 2;
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].variants =
        (BcVariantDef *)calloc(2, sizeof(BcVariantDef));
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].variants[0].nfields = 0;
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].variants[1].nfields = 1;
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].variants[1].field_types =
        (TypeId *)calloc(1, sizeof(TypeId));
    m.types[AEGIR_BUILTIN_TYPE_COUNT + 1u].variants[1].field_types[0] =
        TID_I32;
    CHECK(layout_type(&m, AEGIR_BUILTIN_TYPE_COUNT + 1u, &tl));
    CHECK(tl.size == 8 && tl.align == 4);
    CHECK(layout_enum_variant(&m, AEGIR_BUILTIN_TYPE_COUNT + 1u, 1, &off,
                              NULL) && off == 4);
    bc_module_destroy(&m);
}

static void test_recursive_aggregate_layout(void) {
    BcModule m;
    TypeLayout tl;
    TypeLayout body;
    uint32_t off = 0;
    const char *err = NULL;
    uint32_t base = AEGIR_BUILTIN_TYPE_COUNT;
    bc_module_init(&m);
    init_builtin_types(&m);
    m.ntypes = base + 2u;
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (size_t)m.ntypes * sizeof(BcTypeDef));
    memset(&m.types[base], 0, 2u * sizeof(BcTypeDef));
    m.types[base].kind = (uint32_t)TY_STRUCT;
    m.types[base].nfields = 2u;
    m.types[base].field_types = (TypeId *)calloc(2u, sizeof(TypeId));
    m.types[base].field_types[0] = TID_I32;
    m.types[base].field_types[1] = base + 1u;
    m.types[base + 1u].kind = (uint32_t)TY_ENUM;
    m.types[base + 1u].nvariants = 2u;
    m.types[base + 1u].variants =
        (BcVariantDef *)calloc(2u, sizeof(BcVariantDef));
    m.types[base + 1u].variants[0].nfields = 0u;
    m.types[base + 1u].variants[1].nfields = 1u;
    m.types[base + 1u].variants[1].field_types =
        (TypeId *)calloc(1u, sizeof(TypeId));
    m.types[base + 1u].variants[1].field_types[0] = base;
    CHECK(layout_type_is_recursive(&m, base));
    CHECK(layout_type_is_recursive(&m, base + 1u));
    CHECK(layout_type(&m, base, &tl) && tl.size == 8 && tl.align == 8);
    CHECK(layout_type(&m, base + 1u, &tl) && tl.size == 8 && tl.align == 8);
    CHECK(layout_aggregate_body(&m, base, &body));
    CHECK(body.size == 16u && body.align == 8u);
    CHECK(layout_aggregate_body(&m, base + 1u, &body));
    CHECK(body.size == 16u && body.align == 8u);
    CHECK(layout_struct_field(&m, base, 0u, &off, NULL) && off == 0u);
    CHECK(layout_struct_field(&m, base, 1u, &off, NULL) && off == 8u);
    CHECK(layout_validate_recursive_aggregates(&m, &err));
    CHECK(layout_enum_variant(&m, base + 1u, 1u, &off, NULL) && off == 8u);
    /* An uninhabited by-value cycle is rejected by layout validation. */
    m.ntypes = base + 3u;
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (size_t)m.ntypes * sizeof(BcTypeDef));
    memset(&m.types[base + 2u], 0, sizeof(BcTypeDef));
    m.types[base + 2u].kind = (uint32_t)TY_STRUCT;
    m.types[base + 2u].nfields = 1u;
    m.types[base + 2u].field_types = (TypeId *)calloc(1u, sizeof(TypeId));
    m.types[base + 2u].field_types[0] = base + 2u;
    CHECK(layout_type_is_recursive(&m, base + 2u));
    err = NULL;
    CHECK(!layout_validate_recursive_aggregates(&m, &err));
    CHECK(err != NULL && strstr(err, "uninhabited") != NULL);
    bc_module_destroy(&m);
}

static BcModule *compile_text_module(const char *text, const char *name);
static bool check_text_diag(const char *text, const char *name, DiagCode want,
                            size_t offset);

static void test_optimizer_and_emitter(void) {
    BcModule m = make_minimal_module(0);
    BcFunction *fn = &m.funcs[0];
    OptStats stats;
    const char *err = NULL;
    char *c1 = NULL;
    char *c2 = NULL;
    char *ir1 = NULL;
    char *ir2 = NULL;
    size_t n1 = 0, n2 = 0, in1 = 0, in2 = 0;
    EmitCOptions eo;
    VmResult vr;
    memset(&eo, 0, sizeof(eo));
    free(fn->code);
    fn->code_len = 6;
    fn->code = (BcInstr *)calloc(6, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(2));
    set_ins(&fn->code[1], BC_PUSH_I32, 0, i64_bits(3));
    set_ins(&fn->code[2], BC_ADD_I32, 0, 0);
    set_ins(&fn->code[3], BC_PUSH_I32, 0, i64_bits(0));
    set_ins(&fn->code[4], BC_ADD_I32, 0, 0);
    set_ins(&fn->code[5], BC_RETURN_VALUE, 0, 0);
    CHECK(optimize_module(&m, 2, true, &stats, &err));
    CHECK(stats.folded >= 1);
    CHECK(stats.elided >= 1);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped && vr.exit_value == 5);
    CHECK(emit_c_module(&m, &eo, &c1, &n1, &err));
    CHECK(emit_c_module(&m, &eo, &c2, &n2, &err));
    CHECK(n1 == n2 && memcmp(c1, c2, n1) == 0);
    CHECK(strstr(c1, "rt_print") == NULL);
    CHECK(strstr(c1, "ag_fn_0") != NULL);
    CHECK(bc_format_ir(&m, &ir1, &in1, &err));
    CHECK(bc_format_ir(&m, &ir2, &in2, &err));
    CHECK(in1 == in2 && memcmp(ir1, ir2, in1) == 0);
    CHECK(strstr(ir1, "ir version 9") != NULL);
    free(c1);
    free(c2);
    free(ir1);
    free(ir2);
    bc_module_destroy(&m);

    /* Copy forwarding must be invalidated by aggregate field/array mutation. */
    {
        BcModule *cm = compile_text_module(
            "struct P { i32 x; }\n"
            "i32 main() {\n"
            "    P a = P { x: 1 };\n"
            "    P b = a;\n"
            "    b.x = 7;\n"
            "    return b.x;\n"
            "}\n",
            "copy_invalidation.agr");
        CHECK(cm != NULL);
        if (cm != NULL) {
            OptStats cs;
            CHECK(optimize_module(cm, 2, true, &cs, &err));
            CHECK(bc_verify(cm, &err));
            vr = vm_run(cm);
            CHECK(!vr.trapped && vr.exit_value == 7);
            bc_module_destroy(cm);
            free(cm);
        }
    }

    /* --no-check-elision disables identity elision while keeping semantics. */
    m = make_minimal_module(0);
    fn = &m.funcs[0];
    fn->local_count = 1;
    fn->local_types = (TypeId *)calloc(1, sizeof(TypeId));
    fn->local_types[0] = TID_I32;
    free(fn->code);
    fn->code_len = 5;
    fn->code = (BcInstr *)calloc(5, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(7));
    set_ins(&fn->code[1], BC_STORE, 0, 0);
    set_ins(&fn->code[2], BC_LOAD, 0, 0);
    set_ins(&fn->code[3], BC_PUSH_I32, 0, i64_bits(0));
    set_ins(&fn->code[4], BC_ADD_I32, 0, 0);
    /* add return terminator */
    fn->code = (BcInstr *)xrealloc_or_fatal(fn->code, 6u * sizeof(BcInstr));
    fn->code_len = 6;
    set_ins(&fn->code[5], BC_RETURN_VALUE, 0, 0);
    CHECK(optimize_module(&m, 2, false, &stats, &err));
    CHECK(stats.elided == 0);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped && vr.exit_value == 7);
    bc_module_destroy(&m);

    m = make_minimal_module(0);
    fn = &m.funcs[0];
    fn->local_count = 1;
    fn->local_types = (TypeId *)calloc(1, sizeof(TypeId));
    fn->local_types[0] = TID_I32;
    free(fn->code);
    fn->code_len = 6;
    fn->code = (BcInstr *)calloc(6, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(7));
    set_ins(&fn->code[1], BC_STORE, 0, 0);
    set_ins(&fn->code[2], BC_LOAD, 0, 0);
    set_ins(&fn->code[3], BC_PUSH_I32, 0, i64_bits(0));
    set_ins(&fn->code[4], BC_ADD_I32, 0, 0);
    set_ins(&fn->code[5], BC_RETURN_VALUE, 0, 0);
    CHECK(optimize_module(&m, 2, true, &stats, &err));
    CHECK(stats.elided >= 1);
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(!vr.trapped && vr.exit_value == 7);
    bc_module_destroy(&m);

    /* Trap preservation: 1 / 0 must not be folded away. */
    m = make_minimal_module(0);
    fn = &m.funcs[0];
    free(fn->code);
    fn->code_len = 4;
    fn->code = (BcInstr *)calloc(4, sizeof(BcInstr));
    set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(1));
    set_ins(&fn->code[1], BC_PUSH_I32, 0, i64_bits(0));
    set_ins(&fn->code[2], BC_DIV_I32, 0, 0);
    set_ins(&fn->code[3], BC_RETURN_VALUE, 0, 0);
    CHECK(optimize_module(&m, 2, true, &stats, &err));
    CHECK(bc_verify(&m, &err));
    vr = vm_run(&m);
    CHECK(vr.trapped && vr.trap == VM_TRAP_R0001_DIV);
    bc_module_destroy(&m);

    /* Extern declaration survives v4 bytecode roundtrip. */
    m = make_minimal_module(3);
    m.nfuncs = 2;
    m.funcs = (BcFunction *)xrealloc_or_fatal(m.funcs, 2u * sizeof(BcFunction));
    memset(&m.funcs[1], 0, sizeof(BcFunction));
    {
        BcBuffer buf;
        BcModule dec;
        m.funcs[1].name = (uint8_t *)malloc(3);
        memcpy(m.funcs[1].name, "ext", 3);
        m.funcs[1].name_len = 3;
        m.funcs[1].flags = BC_FUNC_EXTERN;
        m.funcs[1].nparams = 1;
        m.funcs[1].local_count = 1;
        m.funcs[1].local_types = (TypeId *)calloc(1, sizeof(TypeId));
        m.funcs[1].local_types[0] = TID_I32;
        m.funcs[1].ret_type = TID_I32;
        CHECK(bc_verify(&m, &err));
        CHECK(bc_encode(&m, &buf, &err));
        CHECK(bc_decode(buf.data, buf.len, &dec, &err));
        CHECK(bc_verify(&dec, &err));
        CHECK(dec.nfuncs == 2 && dec.funcs[1].flags == BC_FUNC_EXTERN);
        CHECK(dec.funcs[1].name_len == 3 &&
              memcmp(dec.funcs[1].name, "ext", 3) == 0);
        bc_buffer_free(&buf);
        bc_module_destroy(&dec);
    }
    bc_module_destroy(&m);
}

static BcModule *compile_text_module(const char *text, const char *name) {
    AegirCompile c;
    Diag diag;
    int err_no = 0;
    const char *err = NULL;
    BcModule *mod = NULL;
    aegir_compile_init(&c);
    diag_clear(&diag);
    if (aegir_compile_load_text(name, (const uint8_t *)text,
                                strlen(text), &c, &diag, &err_no, true) != 0) {
        aegir_compile_destroy(&c);
        return NULL;
    }
    if (aegir_compile_check(&c, &diag) != 0) {
        aegir_compile_destroy(&c);
        return NULL;
    }
    if (!ir_lower_program(c.prog, c.vsrc != NULL ? c.vsrc : &c.src, &mod,
                          &err)) {
        aegir_compile_destroy(&c);
        return NULL;
    }
    aegir_compile_destroy(&c);
    return mod;
}

static void destroy_text_module(BcModule *mod) {
    if (mod != NULL) {
        bc_module_destroy(mod);
        free(mod);
    }
}

static bool module_has_call_to(const BcModule *mod, const char *name) {
    uint32_t fi;
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        uint32_t pc;
        if (fn->name_len != strlen(name) ||
            memcmp(fn->name, name, fn->name_len) != 0) {
            continue;
        }
        {
            uint32_t caller;
            for (caller = 0; caller < mod->nfuncs; caller++) {
                const BcFunction *cf = &mod->funcs[caller];
                for (pc = 0; pc < cf->code_len; pc++) {
                    if ((BcOp)cf->code[pc].op == BC_CALL &&
                        cf->code[pc].operand == fi) {
                        return true;
                    }
                }
            }
        }
        return false;
    }
    return false;
}

static void test_ffi_callbacks(void) {
    const char *err = NULL;
    const char *ok_src =
        "extern \"C\" i32 apply_cb(fn(i32) -> i32 cb, i32 x) {\n"
        "    unchecked \"proof: callback pointer is valid\" { return cb(x); }\n"
        "}\n"
        "i32 inc(i32 x) { return x + 1; }\n"
        "i32 main() {\n"
        "    unchecked \"proof: callback reference is valid\" {\n"
        "        return apply_cb(inc, 41);\n"
        "    }\n"
        "}\n";
    const char *bad_src =
        "i32 inc(i32 x) { return x + 1; }\n"
        "extern \"C\" i32 install(fn(i32) -> i32 cb) {\n"
        "    fn(i32) -> i32 local = inc;\n"
        "    return 0;\n"
        "}\n"
        "i32 main() { return 0; }\n";
    BcModule *m = compile_text_module(ok_src, "unit_ffi_callbacks.agr");
    OptStats stats;
    EmitCOptions eo;
    char *c = NULL;
    size_t n = 0;
    VmResult vr;
    CHECK(m != NULL);
    if (m != NULL) {
        bool saw_push = false;
        bool saw_indirect = false;
        bool saw_fn_type = false;
        uint32_t i;
        uint32_t pc;
        for (i = 0; i < m->ntypes; i++) {
            if (m->types[i].kind == (uint32_t)TY_FN_PTR) {
                saw_fn_type = true;
            }
        }
        for (i = 0; i < m->nfuncs; i++) {
            for (pc = 0; pc < m->funcs[i].code_len; pc++) {
                if ((BcOp)m->funcs[i].code[pc].op == BC_PUSH_FN) {
                    saw_push = true;
                }
                if ((BcOp)m->funcs[i].code[pc].op == BC_CALL_INDIRECT) {
                    saw_indirect = true;
                }
            }
        }
        CHECK(saw_fn_type && saw_push && saw_indirect);
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 42);
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        memset(&eo, 0, sizeof(eo));
        CHECK(emit_c_module(m, &eo, &c, &n, &err));
        CHECK(c != NULL && strstr(c, "typedef int32_t (*ag_cbtype_") != NULL &&
              strstr(c, "ag_cb_trampoline_") != NULL &&
              strstr(c, "ag_fninvoke_") != NULL);
        free(c);
        destroy_text_module(m);
    }
    CHECK(check_text_diag(bad_src, "unit_ffi_cb_unchecked.agr", E0368,
                          (size_t)(strstr(bad_src, "inc;") - bad_src)));
    {
        void *p = rt_ffi_alloc(8);
        const uint8_t *cp = NULL;
        uint32_t cl = 0;
        char *cs;
        CHECK(p != NULL);
        if (p != NULL) {
            memset(p, 0, 8);
            rt_ffi_free(p);
        }
        CHECK(rt_ffi_strlen((void *)"abc") == 3);
        CHECK(rt_ffi_strlen(NULL) == 0);
        rt_ffi_str_copy((void *)"xyz", &cp, &cl);
        CHECK((cl & RT_STR_LEN_MASK) == 3u && cp != NULL &&
              memcmp(cp, "xyz", 3) == 0);
        rt_str_release(cp, cl);
        cs = (char *)rt_ffi_str_to_cstr((const uint8_t *)"ab", 2);
        CHECK(cs != NULL && strcmp(cs, "ab") == 0);
        rt_ffi_free(cs);
        CHECK(rt_ffi_str_to_cstr((const uint8_t *)"a\0b", 3) == NULL);
    }
}

static void test_bitwise_lex_parse(void) {
    static const TokenKind want[] = {
        TK_AMP, TK_ANDAND, TK_AMP_ASSIGN,
        TK_PIPE, TK_OROR, TK_PIPE_ASSIGN,
        TK_CARET, TK_CARET_ASSIGN, TK_TILDE,
        TK_SHL, TK_SHR, TK_SHL_ASSIGN, TK_SHR_ASSIGN,
        TK_LT, TK_LE, TK_GT, TK_GE, TK_GT
    };
    const char *tokens_src =
        "& && &= | || |= ^ ^= ~ << >> <<= >>= < <= > >= >";
    const char *prec_src =
        "i32 main() { i32 a = 1 + 2 << 3; "
        "i32 b = 1 | 2 ^ 3 & 4; i32 c = ~a; return 0; }";
    const char *dirs_src =
        "struct Box[T] { T v; }\n"
        "void clear_high(&mut i32 p, i32 mask) { *p &= mask; }\n"
        "i32 main() {\n"
        "    Box[Box[i32]] b = Box[Box[i32]] { v: Box[i32] { v: 8 } };\n"
        "    i32 x = b.v.v >> 1;\n"
        "    clear_high(&mut x, 5);\n"
        "    return x;\n"
        "}\n";
    {
        SourceFile src;
        Arena arena;
        TokenList toks;
        Diag diag;
        size_t len = strlen(tokens_src);
        uint8_t *bytes = (uint8_t *)malloc(len);
        size_t i;
        CHECK(bytes != NULL);
        memcpy(bytes, tokens_src, len);
        source_init_take(&src, bytes, len);
        arena_init(&arena);
        diag_clear(&diag);
        memset(&toks, 0, sizeof(toks));
        CHECK(lex_source(&src, &arena, &toks, &diag));
        CHECK(toks.count == sizeof(want) / sizeof(want[0]) + 1u);
        if (toks.count == sizeof(want) / sizeof(want[0]) + 1u) {
            for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
                CHECK(toks.items[i].kind == want[i]);
            }
            CHECK(toks.items[i].kind == TK_EOF);
        }
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    {
        SourceFile src;
        Arena arena;
        TokenList toks;
        Program *prog = NULL;
        Diag diag;
        Stmt *body;
        size_t len = strlen(prec_src);
        uint8_t *bytes = (uint8_t *)malloc(len);
        CHECK(bytes != NULL);
        memcpy(bytes, prec_src, len);
        source_init_take(&src, bytes, len);
        arena_init(&arena);
        diag_clear(&diag);
        memset(&toks, 0, sizeof(toks));
        CHECK(lex_source(&src, &arena, &toks, &diag));
        CHECK(parse_source(&src, &toks, &arena, &diag, &prog));
        if (prog != NULL && prog->nfuncs == 1) {
            body = prog->funcs[0]->body;
            CHECK(body != NULL && body->kind == ST_BLOCK &&
                  body->u.block.count == 4);
            if (body != NULL && body->kind == ST_BLOCK &&
                body->u.block.count == 4) {
                Expr *e0 = body->u.block.items[0]->u.local.init;
                Expr *e1 = body->u.block.items[1]->u.local.init;
                Expr *e2 = body->u.block.items[2]->u.local.init;
                CHECK(e0->kind == EX_CHAIN &&
                      e0->u.chain.ops[0].op == BIN_SHL);
                CHECK(e0->kind == EX_CHAIN &&
                      e0->u.chain.first->kind == EX_CHAIN &&
                      e0->u.chain.first->u.chain.ops[0].op == BIN_ADD);
                CHECK(e1->kind == EX_CHAIN &&
                      e1->u.chain.ops[0].op == BIN_BITOR);
                CHECK(e1->kind == EX_CHAIN &&
                      e1->u.chain.first->kind == EX_INT &&
                      e1->u.chain.rest[0]->kind == EX_CHAIN &&
                      e1->u.chain.rest[0]->u.chain.ops[0].op == BIN_BITXOR);
                CHECK(e1->kind == EX_CHAIN &&
                      e1->u.chain.rest[0]->kind == EX_CHAIN &&
                      e1->u.chain.rest[0]->u.chain.rest[0]->kind == EX_CHAIN &&
                      e1->u.chain.rest[0]->u.chain.rest[0]->u.chain.ops[0].op ==
                          BIN_BITAND);
                CHECK(e2->kind == EX_UNARY &&
                      e2->u.unary.op == UNARY_BITNOT);
            }
        }
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    {
        BcModule *m = compile_text_module(dirs_src, "unit_bitwise_parse.agr");
        VmResult vr;
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, NULL));
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 4);
            destroy_text_module(m);
        }
    }
}

static void test_bitwise_optimizer(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;

    m = compile_text_module(
        "i32 main() {\n"
        "    i32 a = (6 & 3) | (1 << 4);\n"
        "    i32 b = ~0;\n"
        "    return a + b;\n"
        "}\n",
        "unit_bitwise_fold.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.folded >= 4u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 17);
        destroy_text_module(m);
    }

    m = compile_text_module(
        "i32 main() {\n"
        "    i32 x = 1 << 32;\n"
        "    return x;\n"
        "}\n",
        "unit_bitwise_shift_trap.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.folded == 0u);
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0002);
        destroy_text_module(m);
    }
}

static void test_float_lex_parse_runtime(void) {
    const char *lex_src = "1.5 1e10 1_000.25 1.5E-3 1e 0.0";
    {
        SourceFile src;
        Arena arena;
        TokenList toks;
        Diag diag;
        size_t len = strlen(lex_src);
        uint8_t *bytes = (uint8_t *)malloc(len);
        CHECK(bytes != NULL);
        memcpy(bytes, lex_src, len);
        source_init_take(&src, bytes, len);
        arena_init(&arena);
        diag_clear(&diag);
        memset(&toks, 0, sizeof(toks));
        CHECK(lex_source(&src, &arena, &toks, &diag));
        CHECK(toks.count == 8u);
        if (toks.count == 8u) {
            CHECK(toks.items[0].kind == TK_FLOAT);
            CHECK(toks.items[1].kind == TK_FLOAT);
            CHECK(toks.items[2].kind == TK_FLOAT);
            CHECK(toks.items[2].str_len == 7u &&
                  memcmp(toks.items[2].str_data, "1000.25", 7) == 0);
            CHECK(toks.items[3].kind == TK_FLOAT);
            CHECK(toks.items[4].kind == TK_INT);
            CHECK(toks.items[5].kind == TK_IDENT);
            CHECK(toks.items[6].kind == TK_FLOAT);
            CHECK(toks.items[7].kind == TK_EOF);
        }
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    {
        uint64_t bits = 0;
        uint64_t expect = (uint64_t)aegir_f32_to_bits(0.1f);
        CHECK(aegir_float_literal_parse((const uint8_t *)"0.1", 3, true, &bits));
        CHECK(bits == expect);
        CHECK(!aegir_float_literal_parse((const uint8_t *)"1e40", 4, true, &bits));
        CHECK(!aegir_float_literal_parse((const uint8_t *)"1e-46", 5, true, &bits));
        CHECK(!aegir_float_literal_parse((const uint8_t *)"1e400", 5, false, &bits));
        CHECK(!aegir_float_literal_parse((const uint8_t *)"1e-400", 6, false, &bits));
        CHECK(aegir_float_literal_parse((const uint8_t *)"0.0", 3, false, &bits));
        CHECK(bits == 0u);
        CHECK(aegir_float_literal_parse((const uint8_t *)"5e-324", 6, false, &bits));
        CHECK(bits != 0u);
    }
    {
        char buf[64];
        CHECK(rt_add_f32(1.5f, 2.25f) == 3.75f);
        CHECK(rt_mul_f64(2.0, 3.5) == 7.0);
        CHECK(rt_div_f64(1.0, 0.0) == (1.0 / 0.0));
        CHECK(isnan(rt_div_f64(0.0, 0.0)));
        CHECK(rt_f64_to_i32(-2.9) == -2);
        CHECK(rt_f64_to_i32(1e30) == INT32_MAX);
        CHECK(rt_f64_to_i32(-1e30) == INT32_MIN);
        CHECK(rt_f64_to_i32(0.0 / 0.0) == 0);
        CHECK(rt_f64_to_u64(-1.5) == 0u);
        CHECK(rt_f64_to_i64(-1e30) == INT64_MIN);
        CHECK(rt_format_f32(0.1f, buf, sizeof(buf)) == 11u &&
              memcmp(buf, "0.100000001", 11) == 0);
        CHECK(rt_format_f64(0.0 / 0.0, buf, sizeof(buf)) == 3u &&
              memcmp(buf, "nan", 3) == 0);
        CHECK(rt_format_f64(-0.0, buf, sizeof(buf)) == 2u &&
              memcmp(buf, "-0", 2) == 0);
        CHECK(rt_format_f32(1.0f / 0.0f, buf, sizeof(buf)) == 3u &&
              memcmp(buf, "inf", 3) == 0);
    }
    {
        BcModule *m = compile_text_module(
            "i32 main() {\n"
            "    f64 a = 1.5 + 2.25;\n"
            "    f32 b = 1.0 / 3.0;\n"
            "    f64 z = 0.0 / 0.0;\n"
            "    f64 nz = -0.0;\n"
            "    f64 inf = 1.0 / 0.0;\n"
            "    if (a != 3.75) { return 1; }\n"
            "    if (b != 0.333333343) { return 2; }\n"
            "    if (z == z) { return 3; }\n"
            "    if (!(z != z)) { return 4; }\n"
            "    if (!(nz == 0.0)) { return 5; }\n"
            "    if (!(inf > 1.0e300)) { return 6; }\n"
            "    if ((-2.9) as i32 != -2) { return 7; }\n"
            "    if ((1e30) as i32 != 2147483647) { return 8; }\n"
            "    return 0;\n"
            "}\n",
            "unit_float_semantics.agr");
        VmResult vr;
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, NULL));
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 0);
            destroy_text_module(m);
        }
    }
}

static void test_float_optimizer(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    m = compile_text_module(
        "i32 main() {\n"
        "    f64 a = (1.5 + 2.25) * 2.0;\n"
        "    f32 b = 0.1 + 0.2;\n"
        "    f64 z = 0.0 / 0.0;\n"
        "    f64 inf = 1.0 / 0.0;\n"
        "    f64 n = -0.0;\n"
        "    i32 c = 1.5 as f64 as i32;\n"
        "    if (a != 7.5) { return 1; }\n"
        "    if (b != 0.300000012) { return 2; }\n"
        "    if (z == z) { return 3; }\n"
        "    if (!(z != z)) { return 4; }\n"
        "    if (!(inf > 1.0e300)) { return 5; }\n"
        "    if (!(n == 0.0)) { return 6; }\n"
        "    if (c != 1) { return 7; }\n"
        "    return 0;\n"
        "}\n",
        "unit_float_fold.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.folded >= 6u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 0);
        destroy_text_module(m);
    }
}

static void test_optimizer_proofs_and_inlining(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;

    /* Small functions are inlined and bounded branch arithmetic is elided. */
    m = compile_text_module(
        "i64 bump(i64 len, i64 cap) {\n"
        "    if (len < cap) {\n"
        "        return len + 1;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "i32 main() {\n"
        "    return bump(1, 2) as i32;\n"
        "}\n",
        "unit_inline.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.inlined >= 1u);
        CHECK(stats.overflow_elided >= 1u);
        CHECK(!module_has_call_to(m, "bump"));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 2);
        destroy_text_module(m);
    }

    /* --no-check-elision keeps the runtime overflow check. */
    m = compile_text_module(
        "i64 bump(i64 len, i64 cap) {\n"
        "    if (len < cap) {\n"
        "        return len + 1;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "i32 main() {\n"
        "    return bump(1, 2) as i32;\n"
        "}\n",
        "unit_noelide.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, false, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.overflow_elided == 0u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 2);
        destroy_text_module(m);
    }

    /* Unsound overflow elision is impossible (analysis leaves overflow ops
     * checked and runtime still traps R0002). */
    m = compile_text_module(
        "i32 main() {\n"
        "    i64 x = 9223372036854775807;\n"
        "    return (x + 1) as i32;\n"
        "}\n",
        "unit_overflow_trap.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.overflow_elided == 0u);
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0002);
        destroy_text_module(m);
    }

    /* Positive divisor proof elides division checks. */
    m = compile_text_module(
        "i64 divpos(i64 a, i64 b) {\n"
        "    if (b > 0) {\n"
        "        return a / b;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "i32 main() {\n"
        "    return divpos(6, 3) as i32;\n"
        "}\n",
        "unit_div.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.div_elided >= 1u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 2);
        destroy_text_module(m);
    }

    /* Division by a possibly-zero value is never elided and still traps. */
    m = compile_text_module(
        "i32 main() {\n"
        "    i64 a = 6;\n"
        "    i64 b = 0;\n"
        "    return (a / b) as i32;\n"
        "}\n",
        "unit_div_trap.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.div_elided == 0u);
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0001_DIV);
        destroy_text_module(m);
    }

    /* Constant indices into fixed arrays are proven in range. */
    m = compile_text_module(
        "i32 main() {\n"
        "    i32[4] a = [10, 20, 30, 40];\n"
        "    i64 i = 2;\n"
        "    return a[i];\n"
        "}\n",
        "unit_bounds.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.bounds_elided >= 1u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 30);
        destroy_text_module(m);
    }

    /* Out-of-range fixed array access is never elided and still traps. */
    m = compile_text_module(
        "i32 main() {\n"
        "    i32[4] a = [10, 20, 30, 40];\n"
        "    i64 i = 5;\n"
        "    return a[i];\n"
        "}\n",
        "unit_bounds_trap.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.bounds_elided == 0u);
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0010);
        destroy_text_module(m);
    }

    /* Loop ranges via delayed widening: modulo/overflow proofs and the exact
     * computed result match unoptimized execution. */
    {
        const char *loop_src =
            "i64 hash_loop(i64 n) {\n"
            "    if (n > 1000) { n = 1000; }\n"
            "    i64 h = 0;\n"
            "    i64 i = 0;\n"
            "    while (i < n) {\n"
            "        h = (h * 131 + i) % 1000003;\n"
            "        i += 1;\n"
            "    }\n"
            "    return h;\n"
            "}\n"
            "i32 main() { return hash_loop(25) as i32; }\n";
        OptStats plain;
        BcModule *plain_m = compile_text_module(loop_src, "unit_loop_plain.agr");
        CHECK(plain_m != NULL);
        if (plain_m != NULL) {
            CHECK(optimize_module(plain_m, 2, false, &plain, &err));
            CHECK(bc_verify(plain_m, &err));
            m = compile_text_module(loop_src, "unit_loop_opt.agr");
            CHECK(m != NULL);
            if (m != NULL) {
                OptStats opt;
                CHECK(optimize_module(m, 2, true, &opt, &err));
                CHECK(bc_verify(m, &err));
                CHECK(opt.div_elided >= 1u);
                CHECK(opt.overflow_elided >= 1u);
                vr = vm_run(m);
                CHECK(!vr.trapped);
                {
                    VmResult pv = vm_run(plain_m);
                    CHECK(!pv.trapped && vr.exit_value == pv.exit_value);
                }
                destroy_text_module(m);
            }
            destroy_text_module(plain_m);
        }
    }

    /* Loop-carried overflow is never elided: wide recurrence traps R0002 in
     * both optimized and unoptimized execution. */
    {
        const char *trap_src =
            "i32 main() {\n"
            "    i64 sum = 0;\n"
            "    i64 i = 0;\n"
            "    while (i < 30) {\n"
            "        sum = sum * 31 + i;\n"
            "        i += 1;\n"
            "    }\n"
            "    return sum as i32;\n"
            "}\n";
        m = compile_text_module(trap_src, "unit_loop_overflow.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(optimize_module(m, 2, true, &stats, &err));
            CHECK(bc_verify(m, &err));
            vr = vm_run(m);
            CHECK(vr.trapped && vr.trap == VM_TRAP_R0002);
            destroy_text_module(m);
        }
        m = compile_text_module(trap_src, "unit_loop_overflow_o2.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(optimize_module(m, 2, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            vr = vm_run(m);
            CHECK(vr.trapped && vr.trap == VM_TRAP_R0002);
            destroy_text_module(m);
        }
    }

    /* Aggregate/array stack accesses fuse without whole-array copies and keep
     * verifier/trap semantics. */
    {
        char *c = NULL;
        size_t n = 0;
        EmitCOptions eo;
        memset(&eo, 0, sizeof(eo));
        m = compile_text_module(
            "struct Box { i32[4] d; }\n"
            "i32 sum(&Box b) {\n"
            "    i64 i = 0;\n"
            "    i32 s = 0;\n"
            "    while (i < 4) { s += b.d[i]; i += 1; }\n"
            "    return s;\n"
            "}\n"
            "i32 main() {\n"
            "    Box b = Box { d: [1, 2, 3, 4] };\n"
            "    return sum(&b);\n"
            "}\n",
            "unit_emitter_array_fusion.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(optimize_module(m, 2, true, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(emit_c_module(m, &eo, &c, &n, &err));
            CHECK(c != NULL && strstr(c, ".f0.d[") != NULL);
            /* No array value is ever copied. */
            CHECK(c != NULL && strstr(c, ".f0;") == NULL);
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 10);
            free(c);
            destroy_text_module(m);
        }
    }

    /* The verifier rejects an unproven check-elision flag. */
    {
        BcModule mm = make_minimal_module(0);
        BcFunction *f = &mm.funcs[0];
        free(f->code);
        f->local_count = 1;
        f->local_types = (TypeId *)calloc(1, sizeof(TypeId));
        f->local_types[0] = TID_I64;
        f->code_len = 5;
        f->code = (BcInstr *)calloc(5, sizeof(BcInstr));
        set_ins(&f->code[0], BC_LOAD, 0, 0);
        set_ins(&f->code[1], BC_PUSH_I64, 0, i64_bits(1));
        set_ins(&f->code[2], BC_ADD_I64, BC_OPF_NOCHECK, 0);
        set_ins(&f->code[3], BC_CAST, TID_I32, 0);
        set_ins(&f->code[4], BC_RETURN_VALUE, 0, 0);
        err = NULL;
        CHECK(!bc_verify(&mm, &err));
        CHECK(err != NULL && strstr(err, "unproven") != NULL);
        destroy_heap_module(&mm);
    }
}

static TypeId add_i64_option_enum(BcModule *m) {
    TypeId id = m->ntypes;
    m->ntypes = id + 1u;
    m->types = (BcTypeDef *)xrealloc_or_fatal(
        m->types, (size_t)m->ntypes * sizeof(BcTypeDef));
    memset(&m->types[id], 0, sizeof(BcTypeDef));
    m->types[id].kind = (uint32_t)TY_ENUM;
    m->types[id].nvariants = 2u;
    m->types[id].variants = (BcVariantDef *)calloc(2u, sizeof(BcVariantDef));
    CHECK(m->types[id].variants != NULL);
    m->types[id].variants[0].nfields = 0u;
    m->types[id].variants[1].nfields = 1u;
    m->types[id].variants[1].field_types =
        (TypeId *)calloc(1u, sizeof(TypeId));
    CHECK(m->types[id].variants[1].field_types != NULL);
    m->types[id].variants[1].field_types[0] = TID_I64;
    return id;
}

static void test_slot_get_opt_sentinel(void) {
    const char *err = NULL;
    EmitCOptions eo;
    char *c = NULL;
    size_t n = 0;
    memset(&eo, 0, sizeof(eo));

    {
        BcModule m = make_minimal_module(0);
        BcFunction *fn = &m.funcs[0];
        TypeId opt = add_i64_option_enum(&m);
        fn->local_count = 1u;
        fn->local_types = (TypeId *)calloc(1u, sizeof(TypeId));
        CHECK(fn->local_types != NULL);
        fn->local_types[0] = TID_BUF;
        free(fn->code);
        fn->code_len = 7u;
        fn->code = (BcInstr *)calloc(7u, sizeof(BcInstr));
        set_ins(&fn->code[0], BC_LOAD, 0, 0);
        set_ins(&fn->code[1], BC_PUSH_I64, 0, i64_bits(0));
        set_ins(&fn->code[2], BC_PUSH_I64, 0, i64_bits(1));
        set_ins(&fn->code[3], BC_SLOT_GET_OPT, TID_I64, opt);
        set_ins(&fn->code[4], BC_POP, 0, 0);
        set_ins(&fn->code[5], BC_PUSH_I32, 0, i64_bits(0));
        set_ins(&fn->code[6], BC_RETURN_VALUE, 0, 0);
        CHECK(emit_c_module(&m, &eo, &c, &n, &err));
        CHECK(c != NULL &&
              strstr(c, "static const RtBuf ag_buf_zero = { NULL, 0u };") !=
                  NULL);
        free(c);
        bc_module_destroy(&m);
    }
    {
        BcModule m = make_minimal_module(0);
        BcFunction *fn = &m.funcs[0];
        free(fn->code);
        fn->code_len = 3u;
        fn->code = (BcInstr *)calloc(3u, sizeof(BcInstr));
        set_ins(&fn->code[0], BC_PUSH_I32, 0, i64_bits(0));
        set_ins(&fn->code[1], BC_RETURN_VALUE, 0, 0);
        set_ins(&fn->code[2], BC_SLOT_GET_OPT, TID_I64, 0);
        c = NULL;
        n = 0;
        CHECK(emit_c_module(&m, &eo, &c, &n, &err));
        CHECK(c != NULL && strstr(c, "ag_buf_zero") == NULL);
        free(c);
        bc_module_destroy(&m);
    }
}

static void test_ffi_verifier_checks(void) {
    const char *err = NULL;
    BcModule m = make_minimal_module(3);
    TypeId struct_id;

    /* Add a nested flat struct type (S2 { S1 { i32 } }) and an exported
     * function using it: verifier must accept recursively flat FFI structs. */
    m.types = (BcTypeDef *)xrealloc_or_fatal(
        m.types, (size_t)(m.ntypes + 2u) * sizeof(BcTypeDef));
    struct_id = m.ntypes;
    memset(&m.types[struct_id], 0, 2u * sizeof(BcTypeDef));
    m.types[struct_id].kind = (uint32_t)TY_STRUCT;
    m.types[struct_id].nfields = 1u;
    m.types[struct_id].field_types =
        (TypeId *)calloc(1u, sizeof(TypeId));
    m.types[struct_id].field_types[0] = TID_I32;
    m.ntypes++;
    m.types[struct_id + 1u].kind = (uint32_t)TY_STRUCT;
    m.types[struct_id + 1u].nfields = 1u;
    m.types[struct_id + 1u].field_types =
        (TypeId *)calloc(1u, sizeof(TypeId));
    m.types[struct_id + 1u].field_types[0] = struct_id;
    m.ntypes++;

    m.nfuncs = 2u;
    m.funcs = (BcFunction *)xrealloc_or_fatal(m.funcs,
                                              2u * sizeof(BcFunction));
    memset(&m.funcs[1], 0, sizeof(BcFunction));
    m.funcs[1].name = (uint8_t *)malloc(4);
    memcpy(m.funcs[1].name, "exp", 4);
    m.funcs[1].name_len = 3;
    m.funcs[1].flags = BC_FUNC_EXPORT;
    m.funcs[1].nparams = 1;
    m.funcs[1].local_count = 1;
    m.funcs[1].local_types = (TypeId *)calloc(1u, sizeof(TypeId));
    m.funcs[1].local_types[0] = (TypeId)(struct_id + 1u);
    m.funcs[1].ret_type = TID_I32;
    m.funcs[1].code_len = 2u;
    m.funcs[1].code = (BcInstr *)calloc(2u, sizeof(BcInstr));
    set_ins(&m.funcs[1].code[0], BC_PUSH_I32, 0, i64_bits(0));
    set_ins(&m.funcs[1].code[1], BC_RETURN_VALUE, 0, 0);
    CHECK(bc_verify(&m, &err));

    /* Export with a non-FFI-safe parameter type must be rejected. */
    m.funcs[1].local_types[0] = TID_CHAN;
    CHECK(!bc_verify(&m, &err));
    m.funcs[1].local_types[0] = (TypeId)(struct_id + 1u);

    /* Export with a nested non-FFI field (channel handle) must be rejected. */
    m.types[struct_id + 1u].field_types[0] = TID_CHAN;
    CHECK(!bc_verify(&m, &err));
    m.types[struct_id + 1u].field_types[0] = struct_id;

    /* FFI-safe string fields and pointer/ref/slice parameters are accepted. */
    m.types[struct_id + 1u].field_types[0] = TID_STR;
    CHECK(bc_verify(&m, &err));
    m.types[struct_id + 1u].field_types[0] = struct_id;
    m.funcs[1].local_types[0] = TID_STR;
    CHECK(bc_verify(&m, &err));
    m.funcs[1].local_types[0] = (TypeId)(struct_id + 1u);

    /* Extern and export flags cannot both be set. */
    m.funcs[1].flags = BC_FUNC_EXPORT | BC_FUNC_EXTERN;
    CHECK(!bc_verify(&m, &err));
    m.funcs[1].flags = BC_FUNC_EXPORT;

    bc_module_destroy(&m);
}

static void test_optimizer_invariants_and_edges(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    const char *edges_src =
        "i64 pick(i64 idx, i32[4] a) {\n"
        "    if (idx >= 0 && idx < 4) { return a[idx] as i64; }\n"
        "    return -1;\n"
        "}\n"
        "i64 pick_raw(i64 idx, i32[4] a) { return a[idx] as i64; }\n"
        "i64 div_pos(i64 a, i64 b) {\n"
        "    if (b > 0) { return a / b; }\n"
        "    return 0;\n"
        "}\n"
        "i64 div_raw(i64 a, i64 b) { return a / b; }\n"
        "i32 main() {\n"
        "    i32[4] a = [10, 20, 30, 40];\n"
        "    return (pick(2, a) + pick_raw(2, a) - 30 + div_pos(14, 2) + div_raw(14, 2)) as i32;\n"
        "}\n";

    /* Invalid input modules fail closed with a clear optimizer diagnostic. */
    {
        BcModule mm = make_minimal_module(0);
        BcFunction *f = &mm.funcs[0];
        free(f->code);
        f->local_count = 1;
        f->local_types = (TypeId *)calloc(1, sizeof(TypeId));
        f->local_types[0] = TID_I64;
        f->code_len = 5;
        f->code = (BcInstr *)calloc(5, sizeof(BcInstr));
        set_ins(&f->code[0], BC_LOAD, 0, 0);
        set_ins(&f->code[1], BC_PUSH_I64, 0, i64_bits(1));
        set_ins(&f->code[2], BC_ADD_I64, BC_OPF_NOCHECK, 0);
        set_ins(&f->code[3], BC_CAST, TID_I32, 0);
        set_ins(&f->code[4], BC_RETURN_VALUE, 0, 0);
        err = NULL;
        CHECK(!optimize_module(&mm, 2, true, &stats, &err));
        CHECK(err != NULL &&
              strstr(err, "optimizer invariant failed") != NULL &&
              strstr(err, "before pass 'pipeline'") != NULL &&
              strstr(err, "unproven check elision") != NULL);
        destroy_heap_module(&mm);
    }

    /* Per-function check accounting distinguishes removed and retained sites. */
    m = compile_text_module(edges_src, "unit_check_stats.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        {
            uint32_t fi;
            uint32_t be = 0, br = 0, de = 0, dr = 0;
            for (fi = 0; fi < m->nfuncs; fi++) {
                OptCheckStats one;
                optimize_check_stats(&m->funcs[fi], &one);
                be += one.bounds_elided;
                br += one.bounds_retained;
                de += one.div_elided;
                dr += one.div_retained;
            }
            CHECK(be >= 1u && br >= 1u);
            CHECK(de >= 1u && dr >= 1u);
        }
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 44);
        destroy_text_module(m);
    }
    m = compile_text_module(edges_src, "unit_check_stats_noelide.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t fi;
        uint32_t be = 0, de = 0, br = 0, dr = 0;
        CHECK(optimize_module(m, 2, false, &stats, &err));
        CHECK(bc_verify(m, &err));
        for (fi = 0; fi < m->nfuncs; fi++) {
            OptCheckStats one;
            optimize_check_stats(&m->funcs[fi], &one);
            be += one.bounds_elided;
            de += one.div_elided;
            br += one.bounds_retained;
            dr += one.div_retained;
        }
        CHECK(be == 0u && de == 0u && br >= 1u && dr >= 1u);
        destroy_text_module(m);
    }
    m = compile_text_module(edges_src, "unit_check_stats_o0.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t fi;
        uint32_t elided = 0, retained = 0;
        memset(&stats, 0, sizeof(stats));
        CHECK(optimize_module(m, 0, true, &stats, &err));
        CHECK(stats.inlined == 0u && stats.folded == 0u);
        for (fi = 0; fi < m->nfuncs; fi++) {
            OptCheckStats one;
            optimize_check_stats(&m->funcs[fi], &one);
            elided += one.bounds_elided + one.div_elided +
                      one.overflow_elided;
            retained += one.bounds_retained + one.div_retained +
                        one.overflow_retained;
        }
        CHECK(elided == 0u && retained >= 2u);
        destroy_text_module(m);
    }

    /* Aggregate field and array mutations invalidate copy forwarding. */
    m = compile_text_module(
        "struct P { i32 x; i32 y; }\n"
        "i32 main() {\n"
        "    P a = P { x: 1, y: 2 };\n"
        "    P b = a;\n"
        "    b.y = 9;\n"
        "    return b.x * 10 + b.y;\n"
        "}\n",
        "unit_copy_struct_mutation.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 19);
        destroy_text_module(m);
    }
    m = compile_text_module(
        "i32 main() {\n"
        "    i32[3] ar = [1, 2, 3];\n"
        "    i32[3] br = ar;\n"
        "    br[0] += 8;\n"
        "    return br[0] * 10 + br[1];\n"
        "}\n",
        "unit_copy_array_mutation.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 92);
        destroy_text_module(m);
    }

    /* Boolean constant equality folds instead of leaving dead code. */
    m = compile_text_module(
        "i32 main() {\n"
        "    if (true == false) { return 1; }\n"
        "    return 0;\n"
        "}\n",
        "unit_bool_fold.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t pc;
        bool saw_eq = false;
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.folded >= 1u);
        for (pc = 0; pc < m->funcs[m->main_index].code_len; pc++) {
            if (m->funcs[m->main_index].code[pc].op == BC_EQ_BOOL ||
                m->funcs[m->main_index].code[pc].op == BC_NE_BOOL) {
                saw_eq = true;
            }
        }
        CHECK(!saw_eq);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 0);
        destroy_text_module(m);
    }

    /* Inlined callees preserve division and overflow traps. */
    m = compile_text_module(
        "i64 div_mod(i64 a, i64 b) { return a / b; }\n"
        "i32 main() { return div_mod(1, 0) as i32; }\n",
        "unit_inline_trap_div.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.inlined >= 1u);
        CHECK(!module_has_call_to(m, "div_mod"));
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0001_DIV);
        destroy_text_module(m);
    }
    m = compile_text_module(
        "i64 add_max(i64 x) {\n"
        "    if (x > 0) { return x + 9223372036854775807; }\n"
        "    return 0;\n"
        "}\n"
        "i32 main() { return add_max(1) as i32; }\n",
        "unit_inline_trap_overflow.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.inlined >= 1u);
        CHECK(!module_has_call_to(m, "add_max"));
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0002);
        destroy_text_module(m);
    }
}

static bool check_text_diag(const char *text, const char *name,
                            DiagCode want, size_t offset) {
    AegirCompile c;
    Diag diag;
    int err_no = 0;
    bool ok;
    aegir_compile_init(&c);
    diag_clear(&diag);
    if (aegir_compile_load_text(name, (const uint8_t *)text, strlen(text),
                                &c, &diag, &err_no, true) != 0) {
        aegir_compile_destroy(&c);
        return false;
    }
    if (aegir_compile_check(&c, &diag) == 0) {
        aegir_compile_destroy(&c);
        return false;
    }
    ok = diag.code == want && diag.offset == offset;
    aegir_compile_destroy(&c);
    return ok;
}

static bool check_text_load_diag(const char *text, const char *name,
                                 DiagCode want, size_t offset) {
    AegirCompile c;
    Diag diag;
    int err_no = 0;
    bool ok = false;
    aegir_compile_init(&c);
    diag_clear(&diag);
    if (aegir_compile_load_text(name, (const uint8_t *)text, strlen(text),
                                &c, &diag, &err_no, true) != 0) {
        ok = diag.code == want && diag.offset == offset;
    }
    aegir_compile_destroy(&c);
    return ok;
}

static void test_loop_forms_runtime(void) {
    static const TokenKind want[] = {
        TK_KW_LOOP, TK_KW_DO, TK_KW_WHILE, TK_KW_BREAK, TK_KW_CONTINUE
    };
    const char *tokens_src = "loop do while break continue";
    const char *ok_src =
        "i32 main() {\n"
        "    i32 n = 0;\n"
        "    outer: loop {\n"
        "        n = n + 1;\n"
        "        if (n == 2) { continue outer; }\n"
        "        if (n == 3) { break outer; }\n"
        "    }\n"
        "    i32 m = 0;\n"
        "    do {\n"
        "        m = m + 1;\n"
        "    } while (m < 4);\n"
        "    return n * 10 + m;\n"
        "}\n";
    const char *dup_src =
        "i32 main() {\n"
        "    outer: while (false) {\n"
        "        outer: loop { break outer; }\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    const char *contract_src =
        "i32 main() {\n"
        "    loop invariant true; { break; }\n"
        "    return 0;\n"
        "}\n";
    {
        SourceFile src;
        Arena arena;
        TokenList toks;
        Diag diag;
        size_t len = strlen(tokens_src);
        uint8_t *bytes = (uint8_t *)malloc(len);
        size_t i;
        CHECK(bytes != NULL);
        memcpy(bytes, tokens_src, len);
        source_init_take(&src, bytes, len);
        arena_init(&arena);
        diag_clear(&diag);
        memset(&toks, 0, sizeof(toks));
        CHECK(lex_source(&src, &arena, &toks, &diag));
        CHECK(toks.count == sizeof(want) / sizeof(want[0]) + 1u);
        if (toks.count == sizeof(want) / sizeof(want[0]) + 1u) {
            for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
                CHECK(toks.items[i].kind == want[i]);
            }
            CHECK(toks.items[i].kind == TK_EOF);
        }
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    {
        BcModule *m = compile_text_module(ok_src, "unit_loop_forms.agr");
        VmResult vr;
        const char *err = NULL;
        OptStats stats;
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, &err));
            CHECK(optimize_module(m, 2, true, &stats, &err));
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 34);
            destroy_text_module(m);
        }
    }
    CHECK(check_text_diag(dup_src, "unit_loop_label_dup.agr", E0354,
                          (size_t)(strstr(dup_src, "outer: loop") -
                                   dup_src)));
    {
        AegirCompile c;
        Diag diag;
        int err_no = 0;
        aegir_compile_init(&c);
        diag_clear(&diag);
        CHECK(aegir_compile_load_text("unit_loop_contract.agr",
                                      (const uint8_t *)contract_src,
                                      strlen(contract_src), &c, &diag,
                                      &err_no, true) != 0);
        CHECK(diag.code == E0355 &&
              diag.offset == (size_t)(strstr(contract_src, "invariant") -
                                      contract_src));
        aegir_compile_destroy(&c);
    }
}


static void test_goto_labels(void) {
    const char *ok_src =
        "i32 main() {\n"
        "    i32 x = 0;\n"
        "    goto skip;\n"
        "    x = 99;\n"
        "skip:\n"
        "    x = x + 1;\n"
        "    i32 i = 0;\n"
        "again:\n"
        "    i = i + 1;\n"
        "    if (i < 3) { goto again; }\n"
        "    x = x + i;\n"
        "    {\n"
        "        defer { x = x + 5; }\n"
        "        goto out;\n"
        "    }\n"
        "out:\n"
        "    return x;\n"
        "}\n";
    const char *bad_scope =
        "i32 main() {\n"
        "    goto inside;\n"
        "    {\n"
        "        inside: print_i32(1);\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    const char *bad_bypass =
        "i32 main() {\n"
        "    goto after;\n"
        "    i32 x = 1;\n"
        "after:\n"
        "    return 0;\n"
        "}\n";
    const char *bad_defer =
        "i32 main() {\n"
        "    defer {\n"
        "        goto out;\n"
        "    }\n"
        "out:\n"
        "    return 0;\n"
        "}\n";
    {
        SourceFile src;
        Arena arena;
        TokenList toks;
        Diag diag;
        const char *tok_src = "goto";
        size_t len = strlen(tok_src);
        uint8_t *bytes = (uint8_t *)malloc(len);
        CHECK(bytes != NULL);
        memcpy(bytes, tok_src, len);
        source_init_take(&src, bytes, len);
        arena_init(&arena);
        diag_clear(&diag);
        memset(&toks, 0, sizeof(toks));
        CHECK(lex_source(&src, &arena, &toks, &diag));
        CHECK(toks.count == 2u && toks.items[0].kind == TK_KW_GOTO);
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    {
        BcModule *m = compile_text_module(ok_src, "unit_goto.agr");
        VmResult vr;
        const char *err = NULL;
        OptStats stats;
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, &err));
            CHECK(optimize_module(m, 2, true, &stats, &err));
            vr = vm_run(m);
            /* x: skip sets 1, i reaches 3, x=4, defer adds 5 -> 9. */
            CHECK(!vr.trapped && vr.exit_value == 9);
            destroy_text_module(m);
        }
    }
    CHECK(check_text_diag(bad_scope, "unit_goto_scope.agr", E0361,
                          (size_t)(strstr(bad_scope, "goto") - bad_scope)));
    CHECK(check_text_diag(bad_bypass, "unit_goto_bypass.agr", E0361,
                          (size_t)(strstr(bad_bypass, "goto") - bad_bypass)));
    CHECK(check_text_diag(bad_defer, "unit_goto_defer.agr", E0357,
                          (size_t)(strstr(bad_defer, "goto") - bad_defer)));
}

static void test_defer_and_for_contracts(void) {
    const char *ok_src =
        "i32 main() {\n"
        "    i32 x = 0;\n"
        "    {\n"
        "        defer { x = x + 5; }\n"
        "        x = x + 1;\n"
        "    }\n"
        "    for (i32 i = 0; i < 4; i += 1) invariant i <= 4; decreases 4 - i; {\n"
        "        if (i == 1) { continue; }\n"
        "        x = x + i * 10;\n"
        "        if (i == 3) { break; }\n"
        "    }\n"
        "    return x;\n"
        "}\n";
    const char *lex_src = "defer";
    const char *defer_bad =
        "i32 main() {\n"
        "    while (true) {\n"
        "        defer break;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    const char *defer_outer =
        "struct S { i32 x; }\n"
        "i32 main() {\n"
        "    S s = S { x: 1 };\n"
        "    defer print_i32(s.x);\n"
        "    return 0;\n"
        "}\n";
    const char *for_bad =
        "i32 main() {\n"
        "    for (i32 i = 0; i < 2; i += 1) decreases true; {\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    {
        SourceFile src;
        Arena arena;
        TokenList toks;
        Diag diag;
        size_t len = strlen(lex_src);
        uint8_t *bytes = (uint8_t *)malloc(len);
        CHECK(bytes != NULL);
        memcpy(bytes, lex_src, len);
        source_init_take(&src, bytes, len);
        arena_init(&arena);
        diag_clear(&diag);
        memset(&toks, 0, sizeof(toks));
        CHECK(lex_source(&src, &arena, &toks, &diag));
        CHECK(toks.count == 2u && toks.items[0].kind == TK_KW_DEFER);
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    {
        BcModule *m = compile_text_module(ok_src, "unit_defer_for.agr");
        VmResult vr;
        const char *err = NULL;
        OptStats stats;
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, &err));
            CHECK(optimize_module(m, 2, true, &stats, &err));
            vr = vm_run(m);
            /* x: 1 + defer 5 = 6; loop adds 0*10, skips 1, adds 2*10 and
             * 3*10 before break = 56. */
            CHECK(!vr.trapped && vr.exit_value == 56);
            destroy_text_module(m);
        }
    }
    CHECK(check_text_diag(defer_bad, "unit_defer_bad.agr", E0357,
                          (size_t)(strstr(defer_bad, "break;") - defer_bad)));
    CHECK(check_text_diag(defer_outer, "unit_defer_outer.agr", E0357,
                          (size_t)(strstr(defer_outer, "s.x") - defer_outer)));
    CHECK(check_text_diag(for_bad, "unit_for_bad.agr", E0333,
                          (size_t)(strstr(for_bad, "true") - for_bad)));
}

static BcFunction *find_function_named(BcModule *m, const char *name) {
    uint32_t i;
    size_t len = strlen(name);
    for (i = 0; i < m->nfuncs; i++) {
        BcFunction *fn = &m->funcs[i];
        if ((size_t)fn->name_len == len && fn->name != NULL &&
            memcmp(fn->name, name, len) == 0) {
            return fn;
        }
    }
    return NULL;
}

static void test_cfg_ssa_layer(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    IrCfg cfg;
    IrSsa ssa;
    char *t1 = NULL;
    char *t2 = NULL;
    size_t l1 = 0;
    size_t l2 = 0;

    m = compile_text_module(
        "i64 sum_to(i64 n) {\n"
        "    i64 acc = 0;\n"
        "    i64 i = 0;\n"
        "    while (i < n) {\n"
        "        acc += i;\n"
        "        i += 1;\n"
        "    }\n"
        "    return acc;\n"
        "}\n"
        "i32 main() { return sum_to(4) as i32; }\n",
        "unit_cfg_loop.agr");
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    CHECK(bc_verify(m, &err));
    {
        BcFunction *fn = find_function_named(m, "sum_to");
        CHECK(fn != NULL);
        if (fn != NULL) {
            uint32_t i;
            bool saw_phi = false;
            CHECK(ir_cfg_build(m, fn, &cfg, &ssa, &err));
            CHECK(ir_cfg_verify(m, fn, &cfg, &ssa, &err));
            CHECK(cfg.nblocks > 1u);
            CHECK(cfg.nloops >= 1u);
            CHECK(cfg.rpo_blocks[0] == 0u);
            CHECK(ssa.available == 1u && ssa.neligible >= 3u &&
                  ssa.neligible <= fn->local_count);
            CHECK(ssa.nversions > ssa.neligible);
            for (i = 0; i < cfg.nloops; i++) {
                CHECK(cfg.blocks[cfg.loops[i].header].is_loop_header == 1u);
                CHECK(cfg.blocks[cfg.loops[i].header].loop_depth >= 1u);
                CHECK(cfg.loops[i].nlatches >= 1u);
                CHECK(cfg.loops[i].nbody >= 1u);
            }
            for (i = 0; i < cfg.nblocks; i++) {
                CHECK(ssa.blocks[i].nphis <= ssa.neligible);
                if (ssa.blocks[i].nphis > 0u) {
                    saw_phi = true;
                }
            }
            CHECK(saw_phi);

            /* Deterministic textual CFG/SSA form. */
            CHECK(ir_cfg_format_module(m, &t1, &l1, &err));
            CHECK(t1 != NULL && strstr(t1, "cfg version 1") != NULL &&
                  strstr(t1, "ssa_entry") != NULL &&
                  strstr(t1, "phi slot=") != NULL);
            CHECK(ir_cfg_format_module(m, &t2, &l2, &err));
            CHECK(l1 == l2 && memcmp(t1, t2, l1) == 0);
            free(t1);
            free(t2);
            t1 = NULL;
            t2 = NULL;

            /* Corrupted CFG block bounds are rejected. */
            {
                uint32_t saved = cfg.blocks[0].end_pc;
                cfg.blocks[0].end_pc = saved + 1u;
                err = NULL;
                CHECK(!ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                CHECK(err != NULL);
                cfg.blocks[0].end_pc = saved;
                CHECK(ir_cfg_verify(m, fn, &cfg, &ssa, &err));
            }
            /* Corrupted successor target is rejected. */
            if (cfg.blocks[0].nsucc > 0u) {
                uint32_t saved = cfg.blocks[0].succ[0].target;
                cfg.blocks[0].succ[0].target =
                    saved == 0u ? 1u : 0u;
                err = NULL;
                CHECK(!ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                cfg.blocks[0].succ[0].target = saved;
                CHECK(ir_cfg_verify(m, fn, &cfg, &ssa, &err));
            }
            /* Corrupted dominator is rejected. */
            {
                uint32_t target = cfg.nblocks > 1u ? 1u : 0u;
                uint32_t saved = cfg.blocks[target].idom;
                cfg.blocks[target].idom = cfg.nblocks;
                err = NULL;
                CHECK(!ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                cfg.blocks[target].idom = saved;
                CHECK(ir_cfg_verify(m, fn, &cfg, &ssa, &err));
            }
            /* Corrupted phi incoming and load use versions are rejected. */
            {
                uint32_t bi;
                bool mutated = false;
                for (bi = 0; bi < ssa.nblocks && !mutated; bi++) {
                    IrSsaBlock *blk = &ssa.blocks[bi];
                    if (blk->nphis > 0u && blk->phis[0].nincoming > 0u) {
                        uint32_t saved = blk->phis[0].incoming[0];
                        blk->phis[0].incoming[0] =
                            saved == 1u ? 0u : 1u;
                        err = NULL;
                        CHECK(!ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                        blk->phis[0].incoming[0] = saved;
                        CHECK(ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                        mutated = true;
                    }
                }
                CHECK(mutated);
            }
            {
                uint32_t pc;
                bool mutated = false;
                for (pc = 0; pc < fn->code_len && !mutated; pc++) {
                    if (ssa.instrs[pc].use_version != 0u) {
                        uint32_t saved = ssa.instrs[pc].use_version;
                        ssa.instrs[pc].use_version =
                            saved >= ssa.nversions ? 0u : ssa.nversions + 1u;
                        err = NULL;
                        CHECK(!ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                        ssa.instrs[pc].use_version = saved;
                        CHECK(ir_cfg_verify(m, fn, &cfg, &ssa, &err));
                        mutated = true;
                    }
                }
                CHECK(mutated);
            }
            ir_cfg_destroy(&cfg);
            ir_ssa_destroy(&ssa);
        }
    }
    destroy_text_module(m);

    /* Malformed bytecode jump targets fail CFG construction closed. */
    {
        BcModule mm = make_minimal_module(0);
        BcFunction *f = &mm.funcs[0];
        free(f->code);
        f->code_len = 2;
        f->code = (BcInstr *)calloc(2, sizeof(BcInstr));
        set_ins(&f->code[0], BC_JMP, 99, 0);
        set_ins(&f->code[1], BC_RETURN_VALUE, 0, 0);
        err = NULL;
        CHECK(!ir_cfg_build(&mm, f, &cfg, &ssa, &err));
        CHECK(err != NULL && strstr(err, "jump target") != NULL);
        destroy_heap_module(&mm);
    }
    /* Bounded SSA analysis is unavailable above 128 locals; CFG still
     * builds and verifies and optimizations retain checked behavior. */
    {
        BcModule mm = make_minimal_module(0);
        BcFunction *f = &mm.funcs[0];
        uint32_t i;
        free(f->code);
        f->ret_type = TID_VOID;
        f->local_count = 129;
        f->local_types = (TypeId *)calloc(129, sizeof(TypeId));
        for (i = 0; i < 129; i++) {
            f->local_types[i] = TID_I32;
        }
        f->code_len = 1;
        f->code = (BcInstr *)calloc(1, sizeof(BcInstr));
        set_ins(&f->code[0], BC_RETURN_VOID, 0, 0);
        CHECK(bc_verify_library(&mm, &err));
        CHECK(ir_cfg_build(&mm, f, &cfg, &ssa, &err));
        CHECK(ssa.available == 0u && ssa.nversions == 0u);
        CHECK(ir_cfg_verify(&mm, f, &cfg, &ssa, &err));
        ir_cfg_destroy(&cfg);
        ir_ssa_destroy(&ssa);
        destroy_heap_module(&mm);
    }

    /* SSA constant propagation through a copy across a branch join and
     * dead-store elimination preserve behavior and report counters. */
    m = compile_text_module(
        "i32 copy_join(bool flag) {\n"
        "    i32 x = 12;\n"
        "    i32 y = x;\n"
        "    if (flag) {\n"
        "        print_i32(0);\n"
        "        print_nl();\n"
        "    }\n"
        "    return y;\n"
        "}\n"
        "i32 dead_branch(bool flag, i32 v) {\n"
        "    i32 unused = 99;\n"
        "    if (flag) {\n"
        "        unused = 7;\n"
        "    }\n"
        "    return v;\n"
        "}\n"
        "i32 main() {\n"
        "    print_i32(copy_join(true));\n"
        "    print_nl();\n"
        "    print_i32(copy_join(false));\n"
        "    print_nl();\n"
        "    return dead_branch(true, 6);\n"
        "}\n",
        "unit_ssa_opt.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        memset(&stats, 0, sizeof(stats));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.const_propagated >= 2u);
        CHECK(stats.dead_stores >= 2u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 6);
        destroy_text_module(m);
    }
    /* Traps around SSA-eliminated stores are preserved. */
    m = compile_text_module(
        "i32 main() {\n"
        "    i32 x = 1;\n"
        "    x = 2;\n"
        "    i64 a = 10;\n"
        "    i64 b = 0;\n"
        "    print_i64(a / b);\n"
        "    return x;\n"
        "}\n",
        "unit_ssa_trap.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        memset(&stats, 0, sizeof(stats));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0001_DIV);
        destroy_text_module(m);
    }
}

static void test_constants(void) {
    BcModule *m;
    VmResult vr;
    const char *err = NULL;
    OptStats stats;
    const char *ok_src =
        "const B: i32 = C * 2;\n"
        "const C: i32 = 21;\n"
        "const S: str = \"hi\";\n"
        "const T: bool = S == \"hi\" && C > 0 && \"ab\" < \"abc\";\n"
        "i32 main() {\n"
        "    if (!T) { return 1; }\n"
        "    print_str(S);\n"
        "    print_nl();\n"
        "    return B;\n"
        "}\n";
    const char *nonconst_src =
        "const X: i32 = bump();\n"
        "i32 bump() { return 1; }\n"
        "i32 main() { return 0; }\n";
    const char *cycle_src =
        "const A: i32 = B;\n"
        "const B: i32 = A;\n"
        "i32 main() { return 0; }\n";
    const char *dup_src =
        "const DUP: i32 = 1;\n"
        "const DUP: i32 = 2;\n"
        "i32 main() { return 0; }\n";

    m = compile_text_module(ok_src, "unit_constants_ok.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(bc_verify(m, &err));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 42);
        destroy_text_module(m);
    }
    CHECK(check_text_diag(nonconst_src, "unit_const_nonconst.agr", E0352,
                          (size_t)(strstr(nonconst_src, "bump()") -
                                   nonconst_src)));
    CHECK(check_text_diag(cycle_src, "unit_const_cycle.agr", E0352,
                          (size_t)(strstr(cycle_src, "A;") - cycle_src)));
    CHECK(check_text_diag(dup_src, "unit_const_dup.agr", E0302,
                          (size_t)(strstr(dup_src, "DUP: i32 = 2") -
                                   dup_src)));
    CHECK(check_text_diag("const X: buf = 1;\ni32 main() { return 0; }\n",
                          "unit_const_type.agr", E0352,
                          (size_t)(strstr("const X: buf = 1;\n", "buf") -
                                   "const X: buf = 1;\n")));
    CHECK(check_text_diag("const X: i32 = 2147483647 + 1;\n"
                          "i32 main() { return 0; }\n",
                          "unit_const_overflow.agr", E0352,
                          (size_t)(strstr("const X: i32 = 2147483647 + 1;\n",
                                          "+") -
                                   "const X: i32 = 2147483647 + 1;\n")));
    CHECK(check_text_diag("const X: i32 = 1;\n"
                          "i32 main() {\n"
                          "    X = 2;\n"
                          "    return 0;\n"
                          "}\n",
                          "unit_const_assign.agr", E0352,
                          (size_t)(strstr("const X: i32 = 1;\n"
                                          "i32 main() {\n"
                                          "    X = 2;\n",
                                          "X = 2") -
                                   "const X: i32 = 1;\n"
                                   "i32 main() {\n"
                                   "    X = 2;\n")));
    CHECK(check_text_diag("const X: i32 = true;\n"
                          "i32 main() { return 0; }\n",
                          "unit_const_mismatch.agr", E0304,
                          (size_t)(strstr("const X: i32 = true;\n", "true") -
                                   "const X: i32 = true;\n")));
    CHECK(check_text_diag("const X: i32 = 2147483648;\n"
                          "i32 main() { return 0; }\n",
                          "unit_const_range.agr", E0317,
                          (size_t)(strstr("const X: i32 = 2147483648;\n",
                                          "2147483648") -
                                   "const X: i32 = 2147483648;\n")));

    {
        const char *block_src =
            "i32 main() {\n"
            "    const B: i32 = 21 * 2;\n"
            "    { const B: i32 = 7; if (B != 7) { return 1; } }\n"
            "    return B;\n"
            "}\n";
        const char *block_nonconst_src =
            "i32 main() {\n"
            "    i32 x = 1;\n"
            "    const X: i32 = x;\n"
            "    return 0;\n"
            "}\n";
        const char *block_cycle_src =
            "i32 main() {\n"
            "    const X: i32 = X;\n"
            "    return 0;\n"
            "}\n";
        const char *block_forward_src =
            "i32 main() {\n"
            "    const X: i32 = Y;\n"
            "    const Y: i32 = 2;\n"
            "    return X;\n"
            "}\n";
        const char *block_dup_src =
            "i32 main() {\n"
            "    const X: i32 = 1;\n"
            "    const X: i32 = 2;\n"
            "    return 0;\n"
            "}\n";
        const char *block_overflow_src =
            "i32 main() {\n"
            "    const X: i32 = 2147483647 + 1;\n"
            "    return 0;\n"
            "}\n";
        m = compile_text_module(block_src, "unit_block_constants_ok.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, &err));
            CHECK(optimize_module(m, 2, true, &stats, &err));
            CHECK(bc_verify(m, &err));
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 42);
            destroy_text_module(m);
        }
        CHECK(check_text_diag(block_nonconst_src,
                              "unit_block_const_nonconst.agr", E0352,
                              (size_t)(strstr(block_nonconst_src, "x;\n"
                                              "    return") -
                                       block_nonconst_src)));
        CHECK(check_text_diag(block_cycle_src,
                              "unit_block_const_cycle.agr", E0352,
                              (size_t)(strstr(block_cycle_src, "X;\n"
                                              "    return") -
                                       block_cycle_src)));
        CHECK(check_text_diag(block_forward_src,
                              "unit_block_const_forward.agr", E0301,
                              (size_t)(strstr(block_forward_src, "Y;\n"
                                              "    const Y") -
                                       block_forward_src)));
        CHECK(check_text_diag(block_dup_src,
                              "unit_block_const_dup.agr", E0302,
                              (size_t)(strstr(block_dup_src, "X: i32 = 2") -
                                       block_dup_src)));
        CHECK(check_text_diag(block_overflow_src,
                              "unit_block_const_overflow.agr", E0352,
                              (size_t)(strstr(block_overflow_src, "+ 1") -
                                       block_overflow_src)));
    }
}

static void test_string_ops(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    const char *bad_order =
        "i32 main() {\n"
        "    str s = \"abc\";\n"
        "    bool b = s < 1;\n"
        "    return 0;\n"
        "}\n";
    const char *bad_base =
        "i32 main() {\n"
        "    i32 x = 1;\n"
        "    return x[0];\n"
        "}\n";
    const char *bad_idx =
        "i32 main() {\n"
        "    str s = \"abc\";\n"
        "    return s[true];\n"
        "}\n";
    const char *bad_assign =
        "i32 main() {\n"
        "    str s = \"abc\";\n"
        "    s[0] = 65;\n"
        "    return 0;\n"
        "}\n";

    CHECK(rt_str_cmp((const uint8_t *)"abc", 3,
                     (const uint8_t *)"abd", 3) < 0);
    CHECK(rt_str_cmp((const uint8_t *)"ab", 2,
                     (const uint8_t *)"abc", 3) < 0);
    CHECK(rt_str_cmp((const uint8_t *)"abc", 3,
                     (const uint8_t *)"ab", 2) > 0);
    CHECK(rt_str_cmp((const uint8_t *)"abc", 3,
                     (const uint8_t *)"abc", 3) == 0);
    CHECK(rt_str_cmp((const uint8_t *)"\xc3\xa9", 2,
                     (const uint8_t *)"z", 1) > 0);

    m = compile_text_module(
        "const BEFORE: bool = \"ab\" < \"abc\";\n"
        "i32 main() {\n"
        "    str s = \"abc\";\n"
        "    if (!BEFORE) { return 1; }\n"
        "    if (s[1] != 98) { return 2; }\n"
        "    if (\"abc\"[1] != 98) { return 3; }\n"
        "    if (!(\"abc\" < \"abd\")) { return 4; }\n"
        "    if (\"abc\" >= \"abd\") { return 5; }\n"
        "    return s[0] as i32;\n"
        "}\n",
        "unit_string_ops.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        BcModule decoded;
        BcBuffer buf;
        CHECK(bc_verify(m, &err));
        CHECK(bc_encode(m, &buf, &err));
        CHECK(bc_decode(buf.data, buf.len, &decoded, &err));
        CHECK(bc_verify(&decoded, &err));
        vr = vm_run(&decoded);
        CHECK(!vr.trapped && vr.exit_value == 97);
        bc_module_destroy(&decoded);
        bc_buffer_free(&buf);
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.folded >= 3u);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 97);
        destroy_text_module(m);
    }

    m = compile_text_module(
        "i32 main() { return \"abc\"[3]; }\n",
        "unit_string_oob.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0011);
        destroy_text_module(m);
    }

    CHECK(check_text_diag(bad_order, "unit_string_order.agr", E0314,
                          (size_t)(strstr(bad_order, "<") - bad_order)));
    CHECK(check_text_diag(bad_base, "unit_string_base.agr", E0344,
                          (size_t)(strstr(bad_base, "[") - bad_base)));
    CHECK(check_text_diag(bad_idx, "unit_string_idx.agr", E0344,
                          (size_t)(strstr(bad_idx, "true") - bad_idx)));
    CHECK(check_text_diag(bad_assign, "unit_string_assign.agr", E0344,
                          (size_t)(strstr(bad_assign, "[") - bad_assign)));
}

static void test_string_interpolation(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    char buf[64];
    const uint8_t *sp = NULL;
    uint32_t sn = 0;
    const char *bad_struct =
        "struct S { i32 x; }\n"
        "i32 main() {\n"
        "    S s = S { x: 1 };\n"
        "    str out = $\"v {s}\";\n"
        "    return 0;\n"
        "}\n";
    const char *bad_void =
        "i32 main() {\n"
        "    str out = $\"v {print_nl()}\";\n"
        "    return 0;\n"
        "}\n";
    const char *bad_range =
        "i32 main() {\n"
        "    str out = $\"v {2147483648}\";\n"
        "    return 0;\n"
        "}\n";

    CHECK(rt_format_bool(true, buf, sizeof(buf)) == 4u &&
          memcmp(buf, "true", 4) == 0);
    CHECK(rt_format_bool(false, buf, sizeof(buf)) == 5u &&
          memcmp(buf, "false", 5) == 0);
    CHECK(rt_format_i32(INT32_MIN, buf, sizeof(buf)) == 11u &&
          memcmp(buf, "-2147483648", 11) == 0);
    CHECK(rt_format_i64(INT64_MIN, buf, sizeof(buf)) == 20u &&
          memcmp(buf, "-9223372036854775808", 20) == 0);
    CHECK(rt_format_u32(UINT32_MAX, buf, sizeof(buf)) == 10u &&
          memcmp(buf, "4294967295", 10) == 0);
    CHECK(rt_format_u64(UINT64_MAX, buf, sizeof(buf)) == 20u &&
          memcmp(buf, "18446744073709551615", 20) == 0);
    CHECK(rt_format_f32(-0.0f, buf, sizeof(buf)) == 2u &&
          memcmp(buf, "-0", 2) == 0);
    CHECK(rt_format_f64(0.0 / 0.0, buf, sizeof(buf)) == 3u &&
          memcmp(buf, "nan", 3) == 0);
    rt_str_from_i32(42, &sp, &sn);
    CHECK((sn & RT_STR_LEN_MASK) == 2u && sp != NULL &&
          memcmp(sp, "42", 2) == 0);
    rt_str_release(sp, sn);
    rt_str_from_bool(false, &sp, &sn);
    CHECK((sn & RT_STR_LEN_MASK) == 5u && sp != NULL &&
          memcmp(sp, "false", 5) == 0);
    rt_str_release(sp, sn);

    m = compile_text_module(
        "i32 side(i32 x) { return x * 2; }\n"
        "i32 main() {\n"
        "    i32 n = 21;\n"
        "    str s = $\"n={n} side={side(n)} {{}} f={1.5} b={true}\";\n"
        "    str plain = $\"plain\";\n"
        "    if (!str_eq(s, \"n=21 side=42 {} f=1.5 b=true\")) { return 1; }\n"
        "    if (!str_eq(plain, \"plain\")) { return 2; }\n"
        "    return s[0] as i32;\n"
        "}\n",
        "unit_interp_ok.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(bc_verify(m, &err));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 110);
        destroy_text_module(m);
    }

    m = compile_text_module(
        "i32 main() {\n"
        "    str s = $\"a{1}b{true}c{1.5}\";\n"
        "    if (!str_eq(s, \"a1btruec1.5\")) { return 1; }\n"
        "    str t = $\"a{1}b{true}c{1.5}\";\n"
        "    return str_len(t) as i32;\n"
        "}\n",
        "unit_interp_fold.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t i;
        bool saw_from = false;
        bool saw_concat = false;
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        CHECK(stats.folded >= 5u);
        for (i = 0; i < m->funcs[m->main_index].code_len; i++) {
            const BcInstr *ins = &m->funcs[m->main_index].code[i];
            if (ins->op == (uint8_t)BC_STR_FROM) {
                saw_from = true;
            }
            if (ins->op == (uint8_t)BC_CALL_BUILTIN &&
                ins->operand == (uint32_t)BI_STR_CONCAT) {
                saw_concat = true;
            }
        }
        CHECK(!saw_from);
        CHECK(!saw_concat);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 11);
        destroy_text_module(m);
    }

    m = compile_text_module(
        "i32 main() {\n"
        "    str s = $\"value {42}\";\n"
        "    return str_len(s) as i32;\n"
        "}\n",
        "unit_interp_bounds.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 8);
        destroy_text_module(m);
    }
    CHECK(check_text_diag(bad_struct, "unit_interp_struct.agr", E0306,
                          (size_t)(strstr(bad_struct, "s}\"") -
                                   bad_struct)));
    CHECK(check_text_diag(bad_void, "unit_interp_void.agr", E0306,
                          (size_t)(strstr(bad_void, "print_nl") -
                                   bad_void)));
    CHECK(check_text_diag(bad_range, "unit_interp_range.agr", E0317,
                          (size_t)(strstr(bad_range, "2147483648") -
                                   bad_range)));

    {
        FormatSpec fs;
        uint64_t bits;
        memset(&fs, 0, sizeof(fs));
        fs.present = true;
        fs.sign = FMT_SIGN_PLUS;
        fs.zero = true;
        fs.width = 6;
        fs.type = FMT_TYPE_DEC;
        bits = fmt_spec_pack(&fs);
        CHECK(fmt_spec_valid_bits(bits));
        CHECK(fmt_spec_validate_kind(&fs, FMT_VAL_SIGNED, NULL, NULL));
        CHECK(rt_format_spec_i32(42, bits, buf, sizeof(buf)) == 6u &&
              memcmp(buf, "+00042", 6) == 0);
        CHECK(rt_format_spec_i32(-42, bits, buf, sizeof(buf)) == 6u &&
              memcmp(buf, "-00042", 6) == 0);
        memset(&fs, 0, sizeof(fs));
        fs.present = true;
        fs.align = FMT_ALIGN_CENTER;
        fs.width = 5;
        fs.type = FMT_TYPE_STR;
        bits = fmt_spec_pack(&fs);
        CHECK(rt_format_spec_bool(true, bits, buf, sizeof(buf)) == 5u &&
              memcmp(buf, "true ", 5) == 0);
        CHECK(rt_format_spec_str((const uint8_t *)"hi", 2u, bits, buf,
                                 sizeof(buf)) == 5u &&
              memcmp(buf, " hi  ", 5) == 0);
        memset(&fs, 0, sizeof(fs));
        fs.present = true;
        fs.has_precision = true;
        fs.precision = 2;
        fs.type = FMT_TYPE_FIXED;
        bits = fmt_spec_pack(&fs);
        CHECK(rt_format_spec_f64(3.141592653589793, bits, buf, sizeof(buf)) ==
                  4u && memcmp(buf, "3.14", 4) == 0);
        CHECK(rt_format_spec_f32(1.5f, bits, buf, sizeof(buf)) == 4u &&
              memcmp(buf, "1.50", 4) == 0);
    }

    m = compile_text_module(
        "i32 main() {\n"
        "    i32 n = -42;\n"
        "    str s = $\"{n:08}|{255:X}|{1.5:.2f}|{true:>5}\";\n"
        "    if (!str_eq(s, \"-0000042|FF|1.50| true\")) { return 1; }\n"
        "    return 0;\n"
        "}\n",
        "unit_interp_format_runtime.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(bc_verify(m, &err));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 0);
        destroy_text_module(m);
    }

    m = compile_text_module(
        "i32 main() {\n"
        "    str s = $\"{42:05d}|{255:X}|{3.5:.2f}|{true:>5}\";\n"
        "    if (!str_eq(s, \"00042|FF|3.50| true\")) { return 1; }\n"
        "    return str_len(s) as i32;\n"
        "}\n",
        "unit_interp_format_fold.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t i;
        bool saw_from = false;
        bool saw_concat = false;
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        for (i = 0; i < m->funcs[m->main_index].code_len; i++) {
            const BcInstr *ins = &m->funcs[m->main_index].code[i];
            if (ins->op == (uint8_t)BC_STR_FROM) {
                saw_from = true;
            }
            if (ins->op == (uint8_t)BC_CALL_BUILTIN &&
                ins->operand == (uint32_t)BI_STR_CONCAT) {
                saw_concat = true;
            }
        }
        CHECK(!saw_from && !saw_concat);
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 19);
        destroy_text_module(m);
    }

    {
        const char *bad_fmt_width =
            "i32 main() {\n"
            "    str s = $\"x={1:65536}\";\n"
            "    return 0;\n"
            "}\n";
        const char *bad_fmt_type =
            "i32 main() {\n"
            "    bool b = true;\n"
            "    str s = $\"x={b:d}\";\n"
            "    return 0;\n"
            "}\n";
        const char *bad_fmt_prec =
            "i32 main() {\n"
            "    f64 d = 1.0;\n"
            "    str s = $\"x={d:.65f}\";\n"
            "    return 0;\n"
            "}\n";
        CHECK(check_text_load_diag(bad_fmt_width,
                                   "unit_interp_fmt_width.agr", E0360,
                                   (size_t)(strstr(bad_fmt_width, "65536") -
                                            bad_fmt_width)));
        CHECK(check_text_diag(bad_fmt_type, "unit_interp_fmt_type.agr",
                              E0360,
                              (size_t)(strstr(bad_fmt_type, ":d") + 1 -
                                       bad_fmt_type)));
        CHECK(check_text_load_diag(bad_fmt_prec,
                                   "unit_interp_fmt_prec.agr", E0360,
                                   (size_t)(strstr(bad_fmt_prec, "65f") -
                                            bad_fmt_prec)));
    }

    m = compile_text_module(
        "i32 main() {\n"
        "    str s = $\"{1:05d}\";\n"
        "    return str_len(s) as i32;\n"
        "}\n",
        "unit_interp_fmt_verify.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t i;
        bool found = false;
        CHECK(bc_verify(m, &err));
        for (i = 0; i < m->funcs[m->main_index].code_len; i++) {
            BcInstr *ins = &m->funcs[m->main_index].code[i];
            if (ins->op == (uint8_t)BC_STR_FROM) {
                uint64_t bad = ins->imm | (UINT64_C(1) << 40);
                ins->imm = bad;
                CHECK(!bc_verify(m, &err));
                ins->imm = fmt_spec_pack(&(FormatSpec){
                    .present = true, .type = FMT_TYPE_HEX });
                CHECK(bc_verify(m, &err));
                ins->imm = fmt_spec_pack(&(FormatSpec){
                    .present = true, .type = FMT_TYPE_FIXED });
                CHECK(!bc_verify(m, &err));
                found = true;
                break;
            }
        }
        CHECK(found);
        destroy_text_module(m);
    }
}

static void test_match_extensions(void) {
    BcModule *m;
    VmResult vr;
    const char *err = NULL;
    OptStats stats;
    const char *ok_src =
        "enum E { A, B(i32), C }\n"
        "i32 main() {\n"
        "    E e = E::B(20);\n"
        "    i32 x = match (e) {\n"
        "        E::A => 1,\n"
        "        E::B(v) if v > 10 => v * 2,\n"
        "        E::B(v) => v,\n"
        "        _ => 0\n"
        "    };\n"
        "    bool b = true;\n"
        "    i32 y = match (b) { true => 2, false => 0 };\n"
        "    i32 z = match (x + y) { 42 => 42, _ => 0 };\n"
        "    return z;\n"
        "}\n";
    const char *nonexh_src =
        "i32 main() {\n"
        "    i32 n = 1;\n"
        "    i32 x = match (n) { 0 => 1 };\n"
        "    return x;\n"
        "}\n";
    const char *guard_src =
        "i32 main() {\n"
        "    i32 n = 1;\n"
        "    i32 x = match (n) { _ if n => 1 };\n"
        "    return x;\n"
        "}\n";
    const char *arm_src =
        "i32 main() {\n"
        "    i32 n = 1;\n"
        "    bool b = match (n) { _ => 1 };\n"
        "    return 0;\n"
        "}\n";
    const char *dup_src =
        "i32 main() {\n"
        "    i32 n = 1;\n"
        "    match (n) { _ => { } _ => { } }\n"
        "    return 0;\n"
        "}\n";

    m = compile_text_module(ok_src, "unit_match_ok.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(bc_verify(m, &err));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 42);
        destroy_text_module(m);
    }
    CHECK(check_text_diag(nonexh_src, "unit_match_nonexh.agr", E0325,
                          (size_t)(strstr(nonexh_src, "match (") -
                                   nonexh_src)));
    CHECK(check_text_diag(guard_src, "unit_match_guard.agr", E0307,
                          (size_t)(strstr(guard_src, "if n =>") -
                                   guard_src) + 3u));
    CHECK(check_text_diag(arm_src, "unit_match_arm.agr", E0356,
                          (size_t)(strstr(arm_src, "=> 1 }") -
                                   arm_src) + 3u));
    CHECK(check_text_diag(dup_src, "unit_match_dup.agr", E0326,
                          (size_t)(strrchr(dup_src, '_') - dup_src)));
}

static void test_source_line_table(void) {
    {
        static const char text[] = "one\ntwo\r\nthree\n";
        size_t len = strlen(text);
        uint8_t *buf = (uint8_t *)xmalloc_or_fatal(len);
        SourceFile src;
        size_t line = 0, col = 0, start = 0, end = 0;
        memcpy(buf, text, len);
        source_init_take(&src, buf, len);
        CHECK(src.content_start == 0);
        CHECK(src.line_count == 4);
        CHECK(src.line_starts[0] == 0);
        CHECK(src.line_starts[1] == 4);
        CHECK(src.line_starts[2] == 9);
        CHECK(src.line_starts[3] == 15);
        source_position(&src, 0, &line, &col);
        CHECK(line == 1 && col == 1);
        source_position(&src, 8, &line, &col);
        CHECK(line == 2 && col == 5);
        source_position(&src, len, &line, &col);
        CHECK(line == 4 && col == 1);
        source_line_bounds(&src, 2, &start, &end);
        CHECK(start == 4 && end == 7);
        source_line_bounds(&src, 3, &start, &end);
        CHECK(start == 9 && end == 14);
        source_destroy(&src);
    }
    {
        static const uint8_t bom[] = {0xEF, 0xBB, 0xBF, 'a', '\n', 'b'};
        uint8_t *buf = (uint8_t *)xmalloc_or_fatal(sizeof(bom));
        SourceFile src;
        size_t line = 0, col = 0;
        memcpy(buf, bom, sizeof(bom));
        source_init_take(&src, buf, sizeof(bom));
        CHECK(src.content_start == 3);
        CHECK(src.line_count == 2);
        CHECK(src.line_starts[0] == 3);
        CHECK(src.line_starts[1] == 5);
        source_position(&src, 3, &line, &col);
        CHECK(line == 1 && col == 1);
        source_position(&src, 5, &line, &col);
        CHECK(line == 2 && col == 1);
        source_destroy(&src);
    }
    {
        SourceFile src;
        source_init_take(&src, NULL, 0);
        CHECK(src.line_count == 1 && src.line_starts != NULL);
        CHECK(src.line_starts[0] == 0);
        source_destroy(&src);
    }
    {
        size_t len = 512u * 2u;
        size_t i;
        uint8_t *buf = (uint8_t *)xmalloc_or_fatal(len);
        SourceFile src;
        for (i = 0; i < len; i += 2) {
            buf[i] = (uint8_t)'a';
            buf[i + 1] = (uint8_t)'\n';
        }
        source_init_take(&src, buf, len);
        CHECK(src.line_count == 513u);
        CHECK(src.line_starts[0] == 0);
        CHECK(src.line_starts[512] == 1024u);
        source_destroy(&src);
    }
}

static void test_sema_indexes(void) {
    const char *src =
        "struct Box[T] { T value; }\n"
        "T bump[T](Box[T] b, T d) { return b.value + d; }\n"
        "i32 main() {\n"
        "    i32 s = 0;\n"
        "    i32 v0 = 1;\n"
        "    i32 v1 = 2;\n"
        "    i32 v2 = 0;\n"
        "    i32 v3 = 0;\n"
        "    i32 v4 = 0;\n"
        "    i32 v5 = 0;\n"
        "    i32 v6 = 0;\n"
        "    i32 v7 = 0;\n"
        "    i32 v8 = 0;\n"
        "    i32 v9 = 0;\n"
        "    i32 v10 = 0;\n"
        "    i32 v11 = 0;\n"
        "    i32 v12 = 0;\n"
        "    i32 v13 = 0;\n"
        "    i32 v14 = 0;\n"
        "    i32 v15 = 0;\n"
        "    s = s + v0;\n"
        "    s = s + v1;\n"
        "    s = s + v2;\n"
        "    s = s + v3;\n"
        "    s = s + v4;\n"
        "    s = s + v5;\n"
        "    s = s + v6;\n"
        "    s = s + v7;\n"
        "    s = s + v8;\n"
        "    s = s + v9;\n"
        "    s = s + v10;\n"
        "    s = s + v11;\n"
        "    s = s + v12;\n"
        "    s = s + v13;\n"
        "    s = s + v14;\n"
        "    s = s + v15;\n"
        "    {\n"
        "        i32 s = 7;\n"
        "        s = s + 1;\n"
        "        i32 v0 = 100;\n"
        "        s = s + v0;\n"
        "        assert(s == 108);\n"
        "    }\n"
        "    Box[i32] a = Box[i32] { value: s };\n"
        "    s = bump[i32](a, 1);\n"
        "    Box[i32] a2 = Box[i32] { value: s };\n"
        "    i32 q = bump[i32](a2, 2);\n"
        "    s = s + q;\n"
        "    Box[i64] b = Box[i64] { value: 10 };\n"
        "    i64 z = bump[i64](b, 5);\n"
        "    s = s + (z as i32);\n"
        "    return s;\n"
        "}\n";
    BcModule *m = compile_text_module(src, "unit_sema_indexes.agr");
    const char *err = NULL;
    VmResult vr;
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    CHECK(bc_verify(m, &err));
    vr = vm_run(m);
    CHECK(!vr.trapped && vr.exit_value == 25);
    {
        unsigned instances = 0;
        uint32_t i;
        for (i = 0; i < m->nfuncs; i++) {
            if (m->funcs[i].name_len == 4 &&
                memcmp(m->funcs[i].name, "bump", 4) == 0 &&
                m->funcs[i].nparams == 2) {
                instances++;
            }
        }
        CHECK(instances == 2);
    }
    destroy_text_module(m);
}

static void test_globals_prototypes(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    const char *ok_src =
        "global x: i32 = 40;\n"
        "global y: i32 = 2;\n"
        "i32 bump(i32 a);\n"
        "i32 bump(i32 a) {\n"
        "    x = x + a;\n"
        "    return x + y;\n"
        "}\n"
        "i32 main() {\n"
        "    y += 3;\n"
        "    return bump(4);\n"
        "}\n";

    m = compile_text_module(ok_src, "unit_globals_ok.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(m->nglobals == 2);
        CHECK(bc_verify(m, &err));
        {
            BcBuffer buf;
            BcModule dec;
            CHECK(bc_encode(m, &buf, &err));
            CHECK(bc_decode(buf.data, buf.len, &dec, &err));
            CHECK(dec.nglobals == 2);
            CHECK(dec.globals[0].type == TID_I32);
            CHECK(dec.globals[0].init_bits == 40u);
            CHECK(bc_verify(&dec, &err));
            vr = vm_run(&dec);
            CHECK(!vr.trapped && vr.exit_value == 49);
            bc_module_destroy(&dec);
            bc_buffer_free(&buf);
        }
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        {
            uint32_t fi, pc;
            uint32_t gloads = 0;
            uint32_t gstores = 0;
            for (fi = 0; fi < m->nfuncs; fi++) {
                const BcFunction *fn = &m->funcs[fi];
                for (pc = 0; pc < fn->code_len; pc++) {
                    if ((BcOp)fn->code[pc].op == BC_GLOBAL_LOAD) gloads++;
                    if ((BcOp)fn->code[pc].op == BC_GLOBAL_STORE) gstores++;
                }
            }
            CHECK(gloads >= 2u);
            CHECK(gstores >= 2u);
        }
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 49);
        {
            char *c = NULL;
            size_t n = 0;
            EmitCOptions eo;
            memset(&eo, 0, sizeof(eo));
            CHECK(emit_c_module(m, &eo, &c, &n, &err));
            CHECK(c != NULL && strstr(c, "static int32_t ag_g_0 = 40;") != NULL);
            CHECK(c != NULL && strstr(c, "__atomic_load_n(&ag_g_0, __ATOMIC_SEQ_CST)") != NULL);
            CHECK(c != NULL && strstr(c, "__atomic_store_n(&ag_g_1") != NULL);
            free(c);
        }
        destroy_text_module(m);
    }

    /* Prototypes emit no extra function record or code. */
    {
        BcModule *without = compile_text_module(
            "i32 bump(i32 a) { return a + 1; }\n"
            "i32 main() { return bump(1); }\n",
            "unit_proto_without.agr");
        BcModule *with = compile_text_module(
            "i32 bump(i32 a);\n"
            "i32 bump(i32 a) { return a + 1; }\n"
            "i32 main() { return bump(1); }\n",
            "unit_proto_with.agr");
        CHECK(without != NULL && with != NULL);
        if (without != NULL && with != NULL) {
            CHECK(without->nfuncs == with->nfuncs);
            CHECK(without->nglobals == 0 && with->nglobals == 0);
            CHECK(bc_verify(with, &err));
            vr = vm_run(with);
            CHECK(!vr.trapped && vr.exit_value == 2);
        }
        destroy_text_module(without);
        destroy_text_module(with);
    }

    /* Verifier rejects malformed global tables and global operands. */
    m = compile_text_module(
        "global x: i32 = 1;\n"
        "i32 main() { x = 2; return x; }\n",
        "unit_global_bad.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        uint32_t fi, pc;
        TypeId saved_type = m->globals[0].type;
        uint64_t saved_init = m->globals[0].init_bits;
        m->globals[0].type = TID_VOID;
        CHECK(!bc_verify(m, &err));
        m->globals[0].type = saved_type;
        m->globals[0].init_bits = UINT64_C(0x100000000);
        CHECK(!bc_verify(m, &err));
        m->globals[0].init_bits = saved_init;
        CHECK(bc_verify(m, &err));
        for (fi = 0; fi < m->nfuncs; fi++) {
            BcFunction *fn = &m->funcs[fi];
            for (pc = 0; pc < fn->code_len; pc++) {
                if ((BcOp)fn->code[pc].op == BC_GLOBAL_LOAD ||
                    (BcOp)fn->code[pc].op == BC_GLOBAL_STORE) {
                    fn->code[pc].operand = 99;
                    CHECK(!bc_verify(m, &err));
                    fn->code[pc].operand = 0;
                    CHECK(bc_verify(m, &err));
                    fi = m->nfuncs;
                    break;
                }
            }
        }
        destroy_text_module(m);
    }

    /* Diagnostics for globals/prototypes. */
    {
        const char *bad_type = "global x: buf = buf_new();\ni32 main() { return 0; }\n";
        CHECK(check_text_diag(bad_type, "unit_global_type.agr", E0358,
                              (size_t)(strstr(bad_type, "buf") - bad_type)));
        const char *bad_ref =
            "global a: i32 = b;\nglobal b: i32 = a;\ni32 main() { return 0; }\n";
        CHECK(check_text_diag(bad_ref, "unit_global_ref.agr", E0358,
                              (size_t)(strstr(bad_ref, "a:") - bad_ref)));
        const char *bad_proto = "i32 f(i32 x);\ni32 main() { return 0; }\n";
        CHECK(check_text_diag(bad_proto, "unit_proto_missing.agr", E0359,
                              (size_t)(strstr(bad_proto, "f") - bad_proto)));
        const char *bad_borrow =
            "global g: i32 = 1;\nvoid w() {}\n"
            "i32 main() { Thread t = spawn w(); join(t); &g; return 0; }\n";
        CHECK(check_text_diag(bad_borrow, "unit_global_borrow.agr", E0405,
                              (size_t)(strstr(bad_borrow, "&g") - bad_borrow)));
    }

    /* Bytecode v9 runtime globals, reference globals, cleanup, and flags. */
    {
        const char *rt_src =
            "struct Res { i32 id; }\n"
            "drop Res { print_i32(self.id); print_nl(); }\n"
            "global base: i32 = 5;\n"
            "global s: str = \"hi\";\n"
            "global r: f64 = 1.5;\n"
            "global ref: &mut i32 = &mut base;\n"
            "global res: Res = Res { id: 6 };\n"
            "i32 main() { return *ref; }\n";
        m = compile_text_module(rt_src, "unit_global_rt.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(m->nglobals == 5);
            CHECK(m->init_index != UINT32_MAX);
            CHECK(m->fini_index != UINT32_MAX);
            CHECK((m->globals[0].flags & BC_GLOBAL_STATIC) != 0);
            CHECK((m->globals[1].flags & BC_GLOBAL_STATIC) == 0);
            CHECK((m->globals[4].flags & BC_GLOBAL_DROP) != 0);
            CHECK(bc_verify(m, &err));
            {
                BcBuffer buf;
                BcModule dec;
                CHECK(bc_encode(m, &buf, &err));
                CHECK(bc_decode(buf.data, buf.len, &dec, &err));
                CHECK(dec.init_index == m->init_index);
                CHECK(dec.fini_index == m->fini_index);
                CHECK(dec.globals[1].type == TID_STR);
                CHECK(dec.globals[4].flags == m->globals[4].flags);
                CHECK(bc_verify(&dec, &err));
                vr = vm_run(&dec);
                CHECK(!vr.trapped && vr.exit_value == 5);
                bc_module_destroy(&dec);
                bc_buffer_free(&buf);
            }
            {
                char *c = NULL;
                size_t n = 0;
                EmitCOptions eo;
                memset(&eo, 0, sizeof(eo));
                CHECK(emit_c_module(m, &eo, &c, &n, &err));
                CHECK(c != NULL && strstr(c, "rt_atomic_store_f64(&ag_g_2") != NULL);
                CHECK(c != NULL && strstr(c, "rt_global_lock(); ag_g_1 =") != NULL);
                free(c);
            }
            CHECK(optimize_module(m, 2, true, &stats, &err));
            CHECK(bc_verify(m, &err));
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 5);
        }
        destroy_text_module(m);

        const char *generic_src =
            "T id[T](T x) requires true;;\n"
            "U id[U](U y) requires true; { return y; }\n"
            "i32 main() { return id[i32](7) - 7; }\n";
        m = compile_text_module(generic_src, "unit_proto_generic_ok.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            CHECK(bc_verify(m, &err));
            vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 0);
        }
        destroy_text_module(m);

        const char *bad_generic_contract =
            "T id[T](T x) requires true;;\n"
            "U id[U](U y) requires false; { return y; }\n"
            "i32 main() { return 0; }\n";
        CHECK(check_text_diag(bad_generic_contract, "unit_proto_generic_bad.agr",
                              E0359,
                              (size_t)(strstr(bad_generic_contract, "id") -
                                       bad_generic_contract)));
        const char *bad_cycle =
            "global a: i32 = b;\nglobal b: i32 = a;\n"
            "i32 main() { return 0; }\n";
        CHECK(check_text_diag(bad_cycle, "unit_global_cycle.agr", E0358,
                              (size_t)(strstr(bad_cycle, "a:") - bad_cycle)));
    }
}

static void test_traits_constraints(void) {
    const char *src =
        "trait Add { i32 bump(Self v); }\n"
        "impl Add for i32 { i32 bump(i32 v) { return v + 2; } }\n"
        "struct Box[T: Add] { T value; }\n"
        "impl[T: Add] Add for Box[T] {\n"
        "    i32 bump(Box[T] b) { return b.value.bump(); }\n"
        "}\n"
        "i32 main() {\n"
        "    i32 x = 40;\n"
        "    return x.bump();\n"
        "}\n";
    BcModule *m = compile_text_module(src, "unit_traits.agr");
    const char *err = NULL;
    CHECK(m != NULL);
    if (m != NULL) {
        VmResult vr;
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 42);
        destroy_text_module(m);
    }
    {
        const char *missing =
            "trait Show { str show(Self v); }\n"
            "str f[T: Show](T x) { return x.show(); }\n"
            "i32 main() { print_str(f[i32](1)); return 0; }\n";
        CHECK(check_text_diag(missing, "unit_traits_missing.agr", E0363,
                              (size_t)(strstr(missing, "i32]") - missing)));
    }
    {
        const char *overlap =
            "trait Show { str show(Self v); }\n"
            "impl Show for i32 { str show(i32 v) { return \"a\"; } }\n"
            "impl Show for i32 { str show(i32 v) { return \"b\"; } }\n"
            "i32 main() { return 0; }\n";
        {
            const char *first = strstr(overlap, "impl Show for i32");
            const char *second = first != NULL
                                     ? strstr(first + 1, "impl Show for i32")
                                     : NULL;
            CHECK(first != NULL && second != NULL);
            if (second != NULL) {
                CHECK(check_text_diag(overlap, "unit_traits_overlap.agr",
                                      E0364,
                                      (size_t)(second + 5 - overlap)));
            }
        }
    }
    {
        const char *hk =
            "struct Box[T] { T value; }\n"
            "str f[T](Box[T[i32]] x) { return \"x\"; }\n"
            "i32 main() { Box[i32] b = Box[i32] { value: 1 };"
            " print_str(f[i32](b)); return 0; }\n";
        CHECK(check_text_diag(hk, "unit_traits_hk.agr", E0422,
                              (size_t)(strstr(hk, "T[i32]") - hk)));
    }
    {
        const char *assoc =
            "trait Iter { type Item; Self::Item next(Self s); }\n"
            "struct C { i32 n; }\n"
            "impl Iter for C {\n"
            "    type Item = i32;\n"
            "    Self::Item next(C c) { Self::Item v = c.n; return v; }\n"
            "}\n"
            "T::Item take[T: Iter](T v) { return v.next(); }\n"
            "struct Box[T] { T value; }\n"
            "impl Box[i32] { i32 bump(Self b) { return b.value + 1; } }\n"
            "impl[T] Box[T] { T value_of(Box[T] b) { return b.value; } }\n"
            "i32 main() {\n"
            "    C c = C { n: 40 };\n"
            "    i32 x = take[C](c);\n"
            "    Box[i32] b = Box[i32] { value: 1 };\n"
            "    return x + b.bump();\n"
            "}\n";
        BcModule *am = compile_text_module(assoc, "unit_traits_assoc.agr");
        const char *verr = NULL;
        CHECK(am != NULL);
        if (am != NULL) {
            VmResult vr;
            CHECK(bc_verify(am, &verr));
            vr = vm_run(am);
            CHECK(!vr.trapped && vr.exit_value == 42);
            destroy_text_module(am);
        }
    }
    {
        const char *dup =
            "struct Box[T] { T value; }\n"
            "impl Box[i32] { i32 get(Self b) { return 1; } }\n"
            "impl[T] Box[T] { i32 get(Box[T] b) { return 2; } }\n"
            "i32 main() { return 0; }\n";
        const char *first = strstr(dup, "i32 get");
        const char *second = first != NULL
                                 ? strstr(first + 1, "i32 get")
                                 : NULL;
        CHECK(first != NULL && second != NULL);
        if (second != NULL) {
            CHECK(check_text_diag(dup, "unit_traits_dup_inherent.agr",
                                  E0423,
                                  (size_t)(second + 4 - dup)));
        }
    }
    {
        const char *hkarg =
            "struct W[F[_]] { i32 x; }\n"
            "i32 main() { W[i32] w = W[i32] { x: 0 }; return 0; }\n";
        CHECK(check_text_diag(hkarg, "unit_traits_hk_arg.agr", E0422,
                              (size_t)(strstr(hkarg, "i32]") - hkarg)));
    }
}

static void test_slices_pointers(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    TypeLayout tl;
    uint32_t i;
    bool saw_slice = false;
    bool saw_ptr = false;
    const char *ok_src =
        "i32 main() {\n"
        "    i32[2] a = [10, 20];\n"
        "    i32 r = 0;\n"
        "    {\n"
        "        &[i32] s = &a;\n"
        "        r = s[0] + s[1];\n"
        "    }\n"
        "    unchecked \"invariant: p points into a\" {\n"
        "        *mut i32 p = &mut a as *mut i32;\n"
        "        p = p + 1;\n"
        "        *p = 7;\n"
        "    }\n"
        "    return r + a[1];\n"
        "}\n";
    const char *trap_src =
        "i32 main() {\n"
        "    unchecked \"proof: intentional null deref\" {\n"
        "        *i32 p = 0 as *i32;\n"
        "        return *p;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    const char *bad_cast =
        "i32 main() {\n"
        "    i32 x = 1;\n"
        "    *i32 p = &x as *i32;\n"
        "    return 0;\n"
        "}\n";
    const char *bad_deref =
        "i32 f(*i32 p) { return *p; }\n"
        "i32 main() { return 0; }\n";
    const char *bad_arith =
        "void bump(*mut i32 p) {\n"
        "    p = p + 1;\n"
        "}\n"
        "i32 main() { return 0; }\n";
    m = compile_text_module(ok_src, "unit_slices_pointers.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        for (i = AEGIR_BUILTIN_TYPE_COUNT; i < m->ntypes; i++) {
            if (m->types[i].kind == (uint32_t)TY_SLICE_SHARED && !saw_slice) {
                saw_slice = true;
                CHECK(layout_type(m, i, &tl) && tl.size == 16 && tl.align == 8);
            }
            if (m->types[i].kind == (uint32_t)TY_PTR_MUT && !saw_ptr) {
                saw_ptr = true;
                CHECK(layout_type(m, i, &tl) && tl.size == 8 && tl.align == 8);
            }
        }
        CHECK(saw_slice && saw_ptr);
        CHECK(bc_verify(m, &err));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 37);
        destroy_text_module(m);
    }
    m = compile_text_module(trap_src, "unit_null_pointer_trap.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(vr.trapped && vr.trap == VM_TRAP_R0014);
        destroy_text_module(m);
    }
    CHECK(check_text_diag(bad_cast, "unit_ptr_cast.agr", E0368,
                          (size_t)(strstr(bad_cast, "as *i32") - bad_cast)));
    CHECK(check_text_diag(bad_deref, "unit_ptr_deref.agr", E0368,
                          (size_t)(strstr(bad_deref, "return *p") -
                                   bad_deref + 7)));
    CHECK(check_text_diag(bad_arith, "unit_ptr_arith.agr", E0368,
                          (size_t)(strstr(bad_arith, "+ 1") - bad_arith)));
    {
        int arr[2] = {4, 9};
        void *p;
        CHECK(rt_ptr_add(&arr[1], -1, sizeof(int)) == (void *)&arr[0]);
        CHECK(rt_ptr_add(&arr[0], 1, sizeof(int)) == (void *)&arr[1]);
        p = rt_slice_alloc(3, sizeof(int));
        CHECK(p != NULL);
        memset(p, 0, 3 * sizeof(int));
    }
}

static void test_llvm_emitter(void) {
    BcModule *m = compile_text_module(
        "struct Pair { i32 a; i32 b; }\n"
        "enum E { One, Two(i32) }\n"
        "global g: i32 = 7;\n"
        "i32 helper(i32 x) {\n"
        "    i32 y = x * 3 + 1;\n"
        "    bool ok = y > x;\n"
        "    if (ok) { y = y - 2; }\n"
        "    return y;\n"
        "}\n"
        "i32 main() {\n"
        "    Pair p = Pair { a: helper(4), b: 2 };\n"
        "    E e = E::Two(p.a);\n"
        "    i32 v = 0;\n"
        "    match (e) {\n"
        "        E::One => { v = 1; }\n"
        "        E::Two(n) => { v = n + p.b; }\n"
        "    }\n"
        "    g = g + v;\n"
        "    print_i32(g);\n"
        "    print_nl();\n"
        "    return 0;\n"
        "}\n",
        "unit_llvm_ops.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        EmitLlvmOptions lo;
        const char *err = NULL;
        char *ir1 = NULL;
        char *ir2 = NULL;
        char *irf = NULL;
        size_t n1 = 0, n2 = 0, nf = 0;
        memset(&lo, 0, sizeof(lo));
        lo.source_path = "unit_llvm_ops.agr";
        CHECK(emit_llvm_module(m, &lo, &ir1, &n1, &err));
        CHECK(emit_llvm_module(m, &lo, &ir2, &n2, &err));
        CHECK(n1 > 0 && n1 == n2 && memcmp(ir1, ir2, n1) == 0);
        CHECK(strstr(ir1, "target triple") != NULL);
        CHECK(strstr(ir1, "define") != NULL);
        CHECK(strstr(ir1, "@rt_print_i32") != NULL);
        CHECK(strstr(ir1, "ag_chk_add_i32") != NULL);
        CHECK(strstr(ir1, "ag_chk_mul_i32") != NULL);
        CHECK(strstr(ir1, "ag_chk_div_i32") != NULL);
        CHECK(strstr(ir1, "!DILocation") != NULL);
        CHECK(strstr(ir1, "#include") == NULL);
        CHECK(strstr(ir1, "#line") == NULL);
        /* Trap-frame lowering emits enter/set_loc calls only when enabled. */
        CHECK(strstr(ir1, "call void @ag_frame_enter") == NULL);
        lo.trap_frames = true;
        CHECK(emit_llvm_module(m, &lo, &irf, &nf, &err));
        CHECK(nf > 0 && strstr(irf, "call void @ag_frame_enter") != NULL);
        CHECK(strstr(irf, "call void @ag_set_loc") != NULL);
        free(ir1);
        free(ir2);
        free(irf);
        bc_module_destroy(m);
        free(m);
    }

    /* Split-unit options: non-owned definitions are declarations, entry
     * wrapper and globals are emitted by the owning unit only. */
    m = compile_text_module(
        "i32 f(i32 x) {\n"
        "    return x + 1;\n"
        "}\n"
        "i32 main() {\n"
        "    return f(41) - 42;\n"
        "}\n",
        "unit_llvm_split.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        EmitLlvmOptions lo;
        const char *err = NULL;
        bool *defs = (bool *)calloc(m->nfuncs == 0 ? 1u : m->nfuncs,
                                    sizeof(bool));
        char *ir = NULL;
        size_t n = 0;
        CHECK(defs != NULL);
        if (defs != NULL && m->main_index < m->nfuncs) {
            defs[m->main_index] = true;
            memset(&lo, 0, sizeof(lo));
            lo.source_path = "unit_llvm_split.agr";
            lo.emit_defs = defs;
            lo.emit_main = true;
            lo.define_globals = true;
            CHECK(emit_llvm_module(m, &lo, &ir, &n, &err));
            CHECK(ir != NULL && strstr(ir, "declare") != NULL);
            CHECK(ir != NULL && strstr(ir, "define i32 @main(") != NULL);
            free(ir);
            ir = NULL;
            lo.emit_main = false;
            lo.define_globals = false;
            CHECK(emit_llvm_module(m, &lo, &ir, &n, &err));
            CHECK(ir != NULL && strstr(ir, "define i32 @main(") == NULL);
            free(ir);
        }
        free(defs);
        bc_module_destroy(m);
        free(m);
    }

    /* Additional opcode lowering coverage: floats, bitwise/shifts, strings,
     * slices/pointers, casts, arrays, and concurrency primitives. */
    m = compile_text_module(
        "i32 main() {\n"
        "    i64 x = 7;\n"
        "    u64 y = 3;\n"
        "    x = (x << 2) | ((y as i64) & 5);\n"
        "    x = x ^ (~x);\n"
        "    f64 d = x as f64 / 2.0;\n"
        "    f32 e = d as f32 + 1.5;\n"
        "    str s = str_concat(\"ab\", \"cd\");\n"
        "    str part = str_slice(s, 1, 2);\n"
        "    print_i64(x);\n"
        "    print_f64(d);\n"
        "    print_f32(e);\n"
        "    print_str(part);\n"
        "    print_str(s);\n"
        "    print_nl();\n"
        "    return 0;\n"
        "}\n",
        "unit_llvm_more.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        EmitLlvmOptions lo;
        const char *err = NULL;
        char *ir = NULL;
        size_t n = 0;
        memset(&lo, 0, sizeof(lo));
        lo.source_path = "unit_llvm_more.agr";
        CHECK(emit_llvm_module(m, &lo, &ir, &n, &err));
        CHECK(ir != NULL && strstr(ir, "ag_shl_i64") != NULL);
        CHECK(ir != NULL && strstr(ir, "ag_fdiv_f64") != NULL);
        CHECK(ir != NULL && strstr(ir, "ag_fadd_f32") != NULL);
        CHECK(ir != NULL && strstr(ir, "rt_str_concat") != NULL);
        CHECK(ir != NULL && strstr(ir, "rt_str_slice") != NULL);
        CHECK(ir != NULL && strstr(ir, "sitofp i64") != NULL);
        CHECK(ir != NULL && strstr(ir, "fptrunc double") != NULL);
        free(ir);
        bc_module_destroy(m);
        free(m);
    }
}

static void test_error_values_completion(void) {
    const char *err = NULL;
    OptStats stats;
    BcModule *m;
    VmResult vr;
    TypeLayout tl;
    uint32_t i;
    bool saw_fn = false;
    bool saw_make = false;
    bool saw_call_fn = false;
    const char *ok_src =
        "i32 inc(i32 x) { return x + 1; }\n"
        "i32 apply(fn(i32) -> i32 f, i32 x) { return f(x); }\n"
        "fn(i32) -> i32 make_adder(i32 n) {\n"
        "    return fn(i32 x) -> i32 { return x + n; };\n"
        "}\n"
        "enum Low { Code(i32), Flag(bool) }\n"
        "enum High { Level(i32), Info(bool) }\n"
        "impl From[Low] for High {\n"
        "    High from(Low e) {\n"
        "        match (e) {\n"
        "            Low::Code(c) => { return High::Level(c + 10); }\n"
        "            Low::Flag(b) => { return High::Info(b); }\n"
        "        }\n"
        "        return High::Level(0);\n"
        "    }\n"
        "}\n"
        "Option[i32] opt_inc(Option[i32] o) {\n"
        "    i32 v = o?;\n"
        "    return Option[i32]::Some(v + 1);\n"
        "}\n"
        "Result[i32, High] up(Result[i32, Low] r) {\n"
        "    i32 v = r?;\n"
        "    return Result[i32, High]::Ok(v);\n"
        "}\n"
        "i32 main() {\n"
        "    fn(i32) -> i32 add5 = make_adder(5);\n"
        "    i32 a = option_unwrap_or[i32](opt_inc(Option[i32]::Some(10)), 0);\n"
        "    i32 b = apply(add5, 20);\n"
        "    Result[i32, High] r = up(Result[i32, Low]::Err(Low::Code(7)));\n"
        "    match (r) {\n"
        "        Result::Ok(_v) => { return 0; }\n"
        "        Result::Err(e) => {\n"
        "            match (e) {\n"
        "                High::Level(n) => { return a + b + n; }\n"
        "                High::Info(_b) => { return 0; }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return 0;\n"
        "}\n";
    m = compile_text_module(ok_src, "unit_error_values_completion.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        for (i = AEGIR_BUILTIN_TYPE_COUNT; i < m->ntypes; i++) {
            if (m->types[i].kind == (uint32_t)TY_FN && !saw_fn) {
                saw_fn = true;
                CHECK(layout_type(m, i, &tl) && tl.size == 16 &&
                      tl.align == 8);
            }
        }
        for (i = 0; i < m->nfuncs; i++) {
            uint32_t pc;
            for (pc = 0; pc < m->funcs[i].code_len; pc++) {
                if ((BcOp)m->funcs[i].code[pc].op == BC_MAKE_CLOSURE) {
                    saw_make = true;
                }
                if ((BcOp)m->funcs[i].code[pc].op == BC_CALL_FN) {
                    saw_call_fn = true;
                }
            }
        }
        CHECK(saw_fn && saw_make && saw_call_fn);
        CHECK(bc_verify(m, &err));
        CHECK(optimize_module(m, 2, true, &stats, &err));
        CHECK(bc_verify(m, &err));
        vr = vm_run(m);
        CHECK(!vr.trapped && vr.exit_value == 53);
        destroy_text_module(m);
    }
    {
        const char *missing =
            "Result[i32, str] f(i32 x) {\n"
            "    Result[i32, i32] r = Result[i32, i32]::Ok(x);\n"
            "    i32 y = r?;\n"
            "    return Result[i32, str]::Ok(y);\n"
            "}\n"
            "i32 main() { return 0; }\n";
        const char *q = strstr(missing, "r?;");
        CHECK(q != NULL);
        if (q != NULL) {
            CHECK(check_text_diag(missing, "unit_errconv_missing.agr",
                                  E0409, (size_t)(q + 1 - missing)));
        }
    }
    {
        const char *nonvalue =
            "i32 id[T](T x) { return x as i32; }\n"
            "i32 main() {\n"
            "    fn(i32) -> i32 f = id;\n"
            "    return f(1);\n"
            "}\n";
        const char *t = strstr(nonvalue, "= id;");
        CHECK(t != NULL);
        if (t != NULL) {
            CHECK(check_text_diag(nonvalue, "unit_fnvalue_generic.agr",
                                  E0410, (size_t)(t + 2 - nonvalue)));
        }
    }
    {
        const char *capture =
            "struct S { i32 x; }\n"
            "i32 main() {\n"
            "    S s = S { x: 1 };\n"
            "    fn() -> i32 f = fn() -> i32 { return s.x; };\n"
            "    return f();\n"
            "}\n";
        const char *t = strstr(capture, "return s.x");
        CHECK(t != NULL);
        if (t != NULL) {
            CHECK(check_text_diag(capture, "unit_lambda_noncopy.agr",
                                  E0411, (size_t)(t + 7 - capture)));
        }
    }
    {
        const char *option_bad =
            "Option[i32] f(Option[i64] o) {\n"
            "    i64 v = o?;\n"
            "    return Option[i32]::Some(v as i32);\n"
            "}\n"
            "i32 main() { return 0; }\n";
        const char *q = strstr(option_bad, "o?;");
        CHECK(q != NULL);
        if (q != NULL) {
            CHECK(check_text_diag(option_bad, "unit_try_option_payload.agr",
                                  E0348, (size_t)(q + 1 - option_bad)));
        }
    }
    {
        const char *sig =
            "i32 inc(i64 x) { return x as i32; }\n"
            "i32 main() {\n"
            "    fn(i32) -> i32 f = inc;\n"
            "    return f(1);\n"
            "}\n";
        const char *t = strstr(sig, "= inc;");
        CHECK(t != NULL);
        if (t != NULL) {
            CHECK(check_text_diag(sig, "unit_fn_sig_mismatch.agr",
                                  E0370, (size_t)(t + 2 - sig)));
        }
    }
}

static void test_wave1_memory_optimizer_proofs(void) {
    const char *err = NULL;

    /* 1. VM raw-pointer safety checks: UAF, double-free, OOB, valid access. */
    {
        const char *uaf =
            "i32 main() {\n"
            "    unchecked \"test uaf\" {\n"
            "        *mut i64 p = raw_alloc(8);\n"
            "        raw_free(p);\n"
            "        i64 v = *p;\n"
            "        return v as i32;\n"
            "    }\n"
            "}\n";
        BcModule *m = compile_text_module(uaf, "unit_vm_uaf.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            VmResult vr = vm_run(m);
            CHECK(vr.trapped && vr.trap == VM_TRAP_R0000);
            destroy_text_module(m);
        }
    }
    {
        const char *dfree =
            "i32 main() {\n"
            "    unchecked \"test double free\" {\n"
            "        *mut i64 p = raw_alloc(8);\n"
            "        raw_free(p);\n"
            "        raw_free(p);\n"
            "    }\n"
            "    return 0;\n"
            "}\n";
        BcModule *m = compile_text_module(dfree, "unit_vm_dfree.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            VmResult vr = vm_run(m);
            CHECK(vr.trapped && vr.trap == VM_TRAP_R0000);
            destroy_text_module(m);
        }
    }
    {
        const char *oob =
            "i32 main() {\n"
            "    unchecked \"test oob\" {\n"
            "        *mut i64 p = raw_alloc(8);\n"
            "        i64 v = *(p + 1);\n"
            "        raw_free(p);\n"
            "        return v as i32;\n"
            "    }\n"
            "}\n";
        BcModule *m = compile_text_module(oob, "unit_vm_oob.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            VmResult vr = vm_run(m);
            CHECK(vr.trapped && vr.trap == VM_TRAP_R0010);
            destroy_text_module(m);
        }
    }
    {
        const char *ok_raw =
            "i32 main() {\n"
            "    unchecked \"test valid\" {\n"
            "        *mut i64 p = raw_alloc(8);\n"
            "        *p = 77;\n"
            "        i64 v = ptr_atomic_load(p);\n"
            "        u64 end_addr = ptr_addr(p + 1);\n"
            "        raw_free(p);\n"
            "        if (end_addr == 0) { return 1; }\n"
            "        return v as i32;\n"
            "    }\n"
            "}\n";
        BcModule *m = compile_text_module(ok_raw, "unit_vm_raw_ok.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            VmResult vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 77);
            destroy_text_module(m);
        }
    }

    /* 2. Contract-guided check elision (requires & assert). */
    {
        const char *src_bounds =
            "i32 pick(i64 i) requires i >= 0; requires i < 4;\n"
            "{\n"
            "    i32[4] a = [10, 20, 30, 40];\n"
            "    return a[i];\n"
            "}\n"
            "i32 main() { return pick(2); }\n";
        BcModule *m = compile_text_module(src_bounds, "unit_contract_bounds.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(stats.bounds_elided >= 1u);
            {
                VmResult vr = vm_run(m);
                CHECK(!vr.trapped && vr.exit_value == 30);
            }
            destroy_text_module(m);
        }
    }
    {
        const char *src_div =
            "i64 safe_div(i64 x, i64 d) requires d > 0;\n"
            "{\n"
            "    return x / d;\n"
            "}\n"
            "i32 main() { return safe_div(42, 6) as i32; }\n";
        BcModule *m = compile_text_module(src_div, "unit_contract_div.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(stats.div_elided >= 1u);
            {
                VmResult vr = vm_run(m);
                CHECK(!vr.trapped && vr.exit_value == 7);
            }
            destroy_text_module(m);
        }
    }
    {
        const char *src_ovf =
            "i64 bump(i64 x) {\n"
            "    assert(x >= 0);\n"
            "    assert(x <= 1000);\n"
            "    return x + 1;\n"
            "}\n"
            "i32 main() { return bump(41) as i32; }\n";
        BcModule *m = compile_text_module(src_ovf, "unit_assert_ovf.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(stats.overflow_elided >= 1u);
            {
                VmResult vr = vm_run(m);
                CHECK(!vr.trapped && vr.exit_value == 42);
            }
            destroy_text_module(m);
        }
    }

    /* 3. SSA phi constant propagation and constant branch folding. */
    {
        const char *src_phi =
            "i32 phi_const(bool flag) {\n"
            "    i32 x = 0;\n"
            "    if (flag) {\n"
            "        x = 17;\n"
            "    } else {\n"
            "        x = 17;\n"
            "    }\n"
            "    return x;\n"
            "}\n"
            "i32 branch_fold() {\n"
            "    if (true) { return 55; }\n"
            "    return 99;\n"
            "}\n"
            "i32 main() {\n"
            "    return phi_const(true) + phi_const(false) + branch_fold();\n"
            "}\n";
        BcModule *m = compile_text_module(src_phi, "unit_phi_branch.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            IrCfg cfg;
            IrSsa ssa;
            memset(&stats, 0, sizeof(stats));
            memset(&cfg, 0, sizeof(cfg));
            memset(&ssa, 0, sizeof(ssa));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(stats.const_propagated >= 1u);
            CHECK(stats.folded >= 1u);
            if (m->nfuncs > 0u) {
                CHECK(ir_cfg_build(m, &m->funcs[0], &cfg, &ssa, &err));
                CHECK(ir_cfg_verify(m, &m->funcs[0], &cfg, &ssa, &err));
                ir_cfg_destroy(&cfg);
                ir_ssa_destroy(&ssa);
            }
            {
                VmResult vr = vm_run(m);
                CHECK(!vr.trapped && vr.exit_value == 89);
            }
            destroy_text_module(m);
        }
    }

    /* 4. Proof-certificate verifier and Lean 4 exporters. */
    {
        const char *src_cert =
            "i64 inc(i64 x) requires x >= 0; requires x <= 10; { return x + 1; }\n"
            "i32 main() { return inc(4) as i32; }\n";
        BcModule *m = compile_text_module(src_cert, "unit_proof_cert.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            ProofCertificateOptions opts;
            ProofCertificateOptions bad_opts;
            char *cert = NULL;
            size_t cert_len = 0;
            char *tampered = NULL;
            char *lean1 = NULL;
            char *lean2 = NULL;
            size_t lean1_len = 0;
            size_t lean2_len = 0;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            memset(&opts, 0, sizeof(opts));
            opts.compiler_version = AEGIR_VERSION;
            opts.opt_level = 2;
            opts.check_elision = true;
            CHECK(bc_format_proof_certificate(m, &opts, &cert, &cert_len, &err));
            CHECK(cert != NULL && cert_len > 0u);
            CHECK(bc_verify_proof_certificate(m, &opts, cert, cert_len, &err));
            /* Mismatched options must fail verification. */
            bad_opts = opts;
            bad_opts.opt_level = 0;
            CHECK(!bc_verify_proof_certificate(m, &bad_opts, cert, cert_len,
                                               &err));
            /* Tampered hash must fail verification. */
            tampered = (char *)malloc(cert_len + 1u);
            CHECK(tampered != NULL);
            if (tampered != NULL) {
                char *hpos;
                memcpy(tampered, cert, cert_len + 1u);
                hpos = strstr(tampered, "\"ir_sha256\":\"");
                CHECK(hpos != NULL);
                if (hpos != NULL) {
                    char *dig = hpos + strlen("\"ir_sha256\":\"");
                    *dig = (*dig == '0') ? '1' : '0';
                    CHECK(!bc_verify_proof_certificate(m, &opts, tampered,
                                                       cert_len, &err));
                }
                free(tampered);
            }
            /* Deterministic Lean 4 export without proof escapes. */
            CHECK(bc_format_proof_lean(m, &opts, &lean1, &lean1_len, &err));
            CHECK(bc_format_proof_lean(m, &opts, &lean2, &lean2_len, &err));
            CHECK(lean1 != NULL && lean2 != NULL && lean1_len == lean2_len);
            if (lean1 != NULL && lean2 != NULL) {
                CHECK(memcmp(lean1, lean2, lean1_len) == 0);
                CHECK(strstr(lean1, "namespace Aegir.Generated.ProofCert") != NULL);
                CHECK(strstr(lean1, "theorem summary_total_ok") != NULL);
                CHECK(strstr(lean1, "sorry") == NULL);
                CHECK(strstr(lean1, "admit") == NULL);
                CHECK(strstr(lean1, "axiom") == NULL);
            }
            free(cert);
            free(lean1);
            free(lean2);
            destroy_text_module(m);
        }
    }
    {
        const char *src_ver =
            "i64 add1(i64 x) requires x >= 0; ensures result > x; { return x + 1; }\n"
            "i32 main() { return add1(3) as i32; }\n";
        AegirCompile c;
        Diag diag;
        int err_no = 0;
        VerifyOptions vopts;
        VerifyReport *rep = NULL;
        char *lean1 = NULL;
        char *lean2 = NULL;
        size_t lean1_len = 0;
        size_t lean2_len = 0;
        int loaded;
        aegir_compile_init(&c);
        diag_clear(&diag);
        loaded = aegir_compile_load_text("unit_verify_lean.agr",
                                         (const uint8_t *)src_ver,
                                         strlen(src_ver), &c, &diag,
                                         &err_no, true);
        CHECK(loaded == 0);
        if (loaded == 0) {
            int checked = aegir_compile_check(&c, &diag);
            CHECK(checked == 0);
            if (checked == 0) {
                memset(&vopts, 0, sizeof(vopts));
                vopts.no_cache = true;
                vopts.timeout_ms = 2000;
                vopts.build_dir = "/tmp/aegir-unit-verify";
                (void)verify_run(c.prog, c.vsrc != NULL ? c.vsrc : &c.src,
                                 "unit_verify_lean.agr", &vopts, &rep);
                CHECK(rep != NULL);
                if (rep != NULL) {
                    CHECK(verify_format_lean(rep, &lean1, &lean1_len, &err));
                    CHECK(verify_format_lean(rep, &lean2, &lean2_len, &err));
                    CHECK(lean1 != NULL && lean2 != NULL && lean1_len == lean2_len);
                    if (lean1 != NULL && lean2 != NULL) {
                        CHECK(memcmp(lean1, lean2, lean1_len) == 0);
                        CHECK(strstr(lean1, "namespace Aegir.Generated.VerifyObligations") != NULL);
                        CHECK(strstr(lean1, "theorem obligations_length_ok") != NULL);
                        CHECK(strstr(lean1, "sorry") == NULL);
                        CHECK(strstr(lean1, "admit") == NULL);
                        CHECK(strstr(lean1, "axiom") == NULL);
                    }
                    free(lean1);
                    free(lean2);
                    verify_report_free(rep);
                }
            }
        }
        aegir_compile_destroy(&c);
    }
}

static void test_wave2_all_tracks(void) {
    const char *err = NULL;

    /* 1. Runtime empty str_concat zero-alloc fast path & closed chan ring. */
    {
        const uint8_t *a = (const uint8_t *)"hello";
        const uint8_t *p1 = NULL, *p2 = NULL, *p3 = NULL;
        uint32_t l1 = 99, l2 = 99, l3 = 99;
        rt_str_concat(NULL, 0, NULL, 0, &p1, &l1);
        rt_str_concat(a, 5, NULL, 0, &p2, &l2);
        rt_str_concat(NULL, 0, a, 5, &p3, &l3);
        CHECK(l1 == 0);
        CHECK(p2 == a && l2 == 5);
        CHECK(p3 == a && l3 == 5);
    }
    {
        RtChan *c = rt_chan_create(4);
        CHECK(c != NULL);
        if (c != NULL) {
            int64_t v = 0;
            CHECK(rt_chan_send(c, 99));
            rt_chan_close(c);
            CHECK(rt_chan_recv(c, &v) && v == 99);
            CHECK(!rt_chan_recv(c, &v));
        }
    }

    /* 2. NLL borrow release after last use + unused borrow preservation. */
    {
        const char *nll_ok =
            "i32 main() {\n"
            "    i32 x = 10;\n"
            "    &mut i32 r = &mut x;\n"
            "    *r = 25;\n"
            "    x = x + 1;\n"
            "    return x;\n"
            "}\n";
        BcModule *m = compile_text_module(nll_ok, "unit_nll_ok.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            VmResult vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 26);
            destroy_text_module(m);
        }
    }
    {
        const char *nll_unused =
            "i32 main() {\n"
            "    i32 x = 10;\n"
            "    &i32 r = &x;\n"
            "    x = 2;\n"
            "    return 0;\n"
            "}\n";
        const char *pos = strstr(nll_unused, "x = 2;");
        CHECK(pos != NULL);
        if (pos != NULL) {
            CHECK(check_text_diag(nll_unused, "unit_nll_unused.agr",
                                  E0403, (size_t)(pos - nll_unused)));
        }
    }

    /* 3. Field-level partial moves, sibling reads, and field reinit. */
    {
        const char *pmove_ok =
            "struct Inner { i32 v; }\n"
            "struct Pair { Inner a; Inner b; }\n"
            "i32 main() {\n"
            "    Pair p = Pair { a: Inner { v: 10 }, b: Inner { v: 32 } };\n"
            "    Inner x = p.a;\n"
            "    Inner y = p.b;\n"
            "    p.a = Inner { v: 1 };\n"
            "    p.b = Inner { v: 2 };\n"
            "    return x.v + y.v + p.a.v + p.b.v;\n"
            "}\n";
        BcModule *m = compile_text_module(pmove_ok, "unit_pmove_ok.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            VmResult vr = vm_run(m);
            CHECK(!vr.trapped && vr.exit_value == 45);
            destroy_text_module(m);
        }
    }
    {
        const char *pmove_bad =
            "struct Inner { i32 v; }\n"
            "struct Pair { Inner a; Inner b; }\n"
            "i32 main() {\n"
            "    Pair p = Pair { a: Inner { v: 1 }, b: Inner { v: 2 } };\n"
            "    Inner x = p.a;\n"
            "    Pair q = p;\n"
            "    return x.v + q.b.v;\n"
            "}\n";
        const char *pos = strstr(pmove_bad, "= p;");
        CHECK(pos != NULL);
        if (pos != NULL) {
            CHECK(check_text_diag(pmove_bad, "unit_pmove_bad.agr",
                                  E0401, (size_t)(pos + 2 - pmove_bad)));
        }
    }

    /* 4. Short-circuit && / || / ! range refinement + else soundness. */
    {
        const char *and_src =
            "i32 pick_and(i64 i) {\n"
            "    i32[4] a = [1, 2, 3, 4];\n"
            "    if (i >= 0 && i < 4) {\n"
            "        return a[i];\n"
            "    }\n"
            "    return 0;\n"
            "}\n"
            "i32 pick_or(i64 i) {\n"
            "    i32[4] a = [5, 6, 7, 8];\n"
            "    if (i < 0 || i >= 4) {\n"
            "        return 0;\n"
            "    }\n"
            "    return a[i];\n"
            "}\n"
            "i32 pick_not(i64 i) {\n"
            "    i32[4] a = [9, 10, 11, 12];\n"
            "    if (!(i < 0 || i >= 4)) {\n"
            "        return a[i];\n"
            "    }\n"
            "    return 0;\n"
            "}\n"
            "i64 bump_assert(i64 x) {\n"
            "    assert(x >= 0 && x <= 100);\n"
            "    return x + 1;\n"
            "}\n"
            "i32 main() {\n"
            "    return pick_and(2) + pick_or(1) + pick_not(3) + (bump_assert(9) as i32);\n"
            "}\n";
        BcModule *m = compile_text_module(and_src, "unit_sc_refine.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(stats.bounds_elided >= 3u);
            CHECK(stats.overflow_elided >= 1u);
            {
                VmResult vr = vm_run(m);
                CHECK(!vr.trapped && vr.exit_value == 31);
            }
            destroy_text_module(m);
        }
    }
    {
        /* Else branch of `&&` MUST NOT assume the second conjunct is false. */
        const char *else_sound =
            "i32 f(i64 i) {\n"
            "    if (i >= 0 && i < 4) {\n"
            "        return 1;\n"
            "    } else {\n"
            "        i64 x = i - 1;\n"
            "        return x as i32;\n"
            "    }\n"
            "}\n"
            "i32 main() { return f(-1); }\n";
        BcModule *m = compile_text_module(else_sound, "unit_else_sound.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            /* In the else branch, i can be INT64_MIN, so i - 1 must keep overflow check. */
            CHECK(stats.overflow_elided == 0u);
            destroy_text_module(m);
        }
    }

    /* 5. Optimizer: multi-op dead-store DSE, GVN, LICM, and Escape/SROA. */
    {
        const char *opt_src =
            "struct Pt { i64 x; i64 y; }\n"
            "i64 sroa_sum(i64 a, i64 b) {\n"
            "    Pt p = Pt { x: a, y: b };\n"
            "    p.x = p.x + 1;\n"
            "    return p.x + p.y;\n"
            "}\n"
            "i64 licm_sum(i64 a, i64 b, i64 n) {\n"
            "    i64 acc = 0;\n"
            "    i64 i = 0;\n"
            "    while (i < n) {\n"
            "        u64 inv = (a as u64) + (b as u64);\n"
            "        acc = acc + (inv as i64);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    return acc;\n"
            "}\n"
            "i64 dead_chain(u64 a, u64 b) {\n"
            "    u64 unused = (a + b) ^ (a * 3);\n"
            "    return a as i64;\n"
            "}\n"
            "i32 main() {\n"
            "    return (sroa_sum(10, 20) + licm_sum(2, 3, 4) + dead_chain(7, 9)) as i32;\n"
            "}\n";
        BcModule *m = compile_text_module(opt_src, "unit_wave2_opt.agr");
        CHECK(m != NULL);
        if (m != NULL) {
            OptStats stats;
            memset(&stats, 0, sizeof(stats));
            CHECK(optimize_module_ex(m, 2, true, false, &stats, &err));
            CHECK(bc_verify(m, &err));
            CHECK(stats.scalar_replaced >= 1u);
            CHECK(stats.dead_stores >= 1u);
            {
                VmResult vr = vm_run(m);
                CHECK(!vr.trapped && vr.exit_value == 58);
            }
            destroy_text_module(m);
        }
    }
}

static uint32_t le32_at(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

/* Both direct-backend targets are emitted in-process on any host. */
static void test_native_targets(void) {
    BcModule *m = compile_text_module(
        "@repr(c) struct V { f64 x; f64 y; f64 z; }\n"
        "global g: i32 = 7;\n"
        "V scale(V v, f64 k) { return V { x: v.x * k, y: v.y, z: v.z }; }\n"
        "i32 main() {\n"
        "    V v = scale(V { x: 1.5, y: 2.0, z: 3.0 }, 2.0);\n"
        "    if (v.x > 2.0) { g = g + 1; }\n"
        "    print_i32(g); print_nl();\n"
        "    return 0;\n"
        "}\n",
        "unit_native_targets.agr");
    static const struct {
        NativeTarget target;
        uint8_t machine;
        const char *listing;
    } cases[] = {
        {NATIVE_TARGET_X86_64_LINUX, 62, "x86-64"},
        {NATIVE_TARGET_AARCH64_LINUX, 183, "AArch64"},
    };
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        NativeEmitOptions no;
        const char *err = NULL;
        uint8_t *o1 = NULL;
        uint8_t *o2 = NULL;
        char *text = NULL;
        size_t n1 = 0, n2 = 0, nt = 0;
        memset(&no, 0, sizeof(no));
        no.source_path = "unit_native_targets.agr";
        no.target = cases[i].target;
        CHECK(emit_native_object(m, &no, &o1, &n1, &err));
        CHECK(emit_native_object(m, &no, &o2, &n2, &err));
        CHECK(n1 > 64 && n1 == n2 && memcmp(o1, o2, n1) == 0);
        CHECK(n1 > 64 && memcmp(o1, "\177ELF", 4) == 0 &&
              o1[18] == cases[i].machine && o1[19] == 0);
        CHECK(emit_native_asm(m, &no, &text, &nt, &err));
        CHECK(text != NULL && strstr(text, cases[i].listing) != NULL);
        free(o1);
        free(o2);
        free(text);
    }
    bc_module_destroy(m);
    free(m);
}

/* Encodings below were checked against llvm-mc. */
static void test_arm64_encoder(void) {
    X64Asm a;
    a64_init(&a);
    a64_mov_ri64(&a, (XReg)0, UINT64_C(0xFFFFFFFFFFFF1234));
    a64_mov_ri32(&a, (XReg)3, 0x12340000u);
    a64_lea(&a, (XReg)A64_SP, (XReg)A64_SP, -4096);
    a64_ret(&a);
    CHECK(a.text_len == 16);
    if (a.text_len == 16) {
        CHECK(le32_at(a.text) == 0x929db960u);      /* movn x0, #60875 */
        CHECK(le32_at(a.text + 4) == 0x52a24683u);  /* movz w3, #4660, lsl 16 */
        CHECK(le32_at(a.text + 8) == 0xd14007ffu);  /* sub sp, sp, #1, lsl 12 */
        CHECK(le32_at(a.text + 12) == 0xd65f03c0u); /* ret */
    }
    x64_free(&a);
}

static void test_generic_drop_syntax(void) {
    BcModule *m = compile_text_module(
        "struct Res { i32 id; }\n"
        "drop Res { print_i32(self.id); print_nl(); }\n"
        "struct Box[T] { T v; }\n"
        "drop[T] Box[T] { print_str(\"box\"); print_nl(); }\n"
        "struct Pair { Option[Res] a; Res b; }\n"
        "i32 main() {\n"
        "    Box[i32] b = Box[i32] { v: 1 };\n"
        "    Pair p = Pair { a: Option[Res]::None, b: Res { id: 2 } };\n"
        "    return 0;\n"
        "}\n",
        "unit_generic_drop.agr");
    CHECK(m != NULL);
    if (m != NULL) {
        const char *err = NULL;
        CHECK(bc_verify(m, &err));
        bc_module_destroy(m);
        free(m);
    }
}

int test_m3_verify_and_spans(void);

int main(void) {
    test_arena_and_bounds();
    test_bytecode_roundtrip();
    test_verifier_rejects();
    test_decoder_rejects();
    test_m1_cast_and_ref();
    test_m1_struct_and_enum();
    test_runtime_helpers();
    test_runtime_concurrency();
    test_runtime_advanced();
    test_layout();
    test_recursive_aggregate_layout();
    test_optimizer_and_emitter();
    test_slot_get_opt_sentinel();
    test_ffi_verifier_checks();
    test_ffi_callbacks();
    test_bitwise_lex_parse();
    test_bitwise_optimizer();
    test_float_lex_parse_runtime();
    test_float_optimizer();
    test_optimizer_proofs_and_inlining();
    test_optimizer_invariants_and_edges();
    test_cfg_ssa_layer();
    test_constants();
    test_string_ops();
    test_string_interpolation();
    test_loop_forms_runtime();
    test_goto_labels();
    test_defer_and_for_contracts();
    test_match_extensions();
    test_source_line_table();
    test_sema_indexes();
    test_globals_prototypes();
    test_traits_constraints();
    test_slices_pointers();
    test_llvm_emitter();
    test_native_targets();
    test_arm64_encoder();
    test_generic_drop_syntax();
    test_error_values_completion();
    test_wave1_memory_optimizer_proofs();
    test_wave2_all_tracks();
    if (test_m3_verify_and_spans() != 0) {
        failures++;
    }
    if (failures != 0) {
        fprintf(stderr, "%d unit check(s) failed\n", failures);
        return 1;
    }
    printf("%d unit checks passed\n", checks);
    return 0;
}
