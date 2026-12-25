#include "vm/vm.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <pthread.h>

#include "common/io.h"
#include "common/util.h"
#include "ir/builtins.h"
#include "runtime/rt.h"
#include "sema/sema.h"

#define VM_MAX_CALL_DEPTH 1024u
#define VM_INITIAL_STACK 256u

typedef struct Value Value;
typedef struct Agg Agg;
typedef struct VmBuf VmBuf;
typedef struct VmSliceBuf VmSliceBuf;
typedef struct VmClosure VmClosure;

struct VmBuf {
    Value *items;
    uint32_t cap;
    bool shared; /* on vm_shared_bufs: may outlive the thread that made it */
    VmBuf *next;
    VmBuf *spare; /* next released handle of this thread */
};

struct VmSliceBuf {
    Value *items;
    VmSliceBuf *next;
};

struct Value {
    TypeId type;
    union {
        int32_t i32;
        int64_t i64;
        uint32_t u32;
        uint64_t u64;
        float f32;
        double f64;
        bool b;
        struct {
            const uint8_t *data;
            uint32_t len;
        } str;
        Agg *agg;
        Value *ref;
        struct {
            Value *items;
            uint64_t len;
        } slice;
        struct {
            Value *base;
            int64_t index;
            void *raw_base;
        } ptr;
        RtChan *chan;
        RtMutex *mutex;
        RtAtomic *atomic;
        RtThread *thread;
        VmBuf *vbuf;
        uint32_t fn_idx;
        VmClosure *fn;
    } v;
};

struct VmClosure {
    uint32_t func_idx;
    uint32_t nenv;
    Value *env;
};

struct Agg {
    Agg *next;
    Agg *gnext;
    bool shared;
    TypeId type_id;
    uint32_t tag;
    uint32_t nfields;
    Value fields[];
};

typedef struct Frame {
    uint32_t func_idx;
    uint32_t pc;
    size_t base;
    Value *locals;
    uint32_t local_count;
} Frame;

typedef struct VmModuleRef {
    atomic_uint refs;
    BcModule mod;
    Value *global_vals;
    Agg *global_aggs;
    pthread_mutex_t global_lock;
    bool global_lock_init;
} VmModuleRef;

typedef struct VmState {
    const BcModule *mod;
    VmModuleRef *mod_ref;
    const char *source_path;
    uint32_t cur_pc;
    Value *stack;
    size_t sp;
    size_t stack_cap;
    Frame *frames;
    size_t depth;
    Agg *aggs;
    VmBuf *bufs;
    VmBuf *spare_bufs;
    VmSliceBuf *slices;
    Value *tls_vals;
    bool thread_entry;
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
    case VM_TRAP_R0004:
        return "runtime error[R0004]: thread creation failed";
    case VM_TRAP_R0005:
        return "runtime error[R0005]: external call unavailable in VM";
    case VM_TRAP_R0006:
        return "runtime error[R0006]: precondition failed";
    case VM_TRAP_R0007:
        return "runtime error[R0007]: postcondition failed";
    case VM_TRAP_R0008:
        return "runtime error[R0008]: loop invariant failed";
    case VM_TRAP_R0009:
        return "runtime error[R0009]: decreases violation";
    case VM_TRAP_R0010:
        return "runtime error[R0010]: array index out of bounds";
    case VM_TRAP_R0011:
        return "runtime error[R0011]: string index out of bounds";
    case VM_TRAP_R0012:
        return "runtime error[R0012]: assertion failed";
    case VM_TRAP_R0013:
        return "runtime error[R0013]: allocation failed";
    case VM_TRAP_R0014:
        return "runtime error[R0014]: null pointer dereference";
    case VM_TRAP_R0015:
        return "runtime error[R0015]: uncaught exception";
    case VM_TRAP_NONE:
    default:
        return "";
    }
}

static void vm_module_release(VmModuleRef *ref) {
    if (ref == NULL) {
        return;
    }
    if (atomic_fetch_sub(&ref->refs, 1u) == 1u) {
        Agg *ag = ref->global_aggs;
        bc_module_destroy(&ref->mod);
        free(ref->global_vals);
        while (ag != NULL) {
            Agg *next = ag->next;
            free(ag);
            ag = next;
        }
        if (ref->global_lock_init) {
            pthread_mutex_destroy(&ref->global_lock);
        }
        free(ref);
    }
}

static VmModuleRef *vm_module_retain(VmModuleRef *ref) {
    atomic_fetch_add(&ref->refs, 1u);
    return ref;
}

static VmModuleRef *vm_module_clone(const BcModule *src, TrapCode *trap) {
    VmModuleRef *ref;
    BcBuffer buf;
    const char *err = NULL;
    memset(&buf, 0, sizeof(buf));
    ref = (VmModuleRef *)calloc(1, sizeof(VmModuleRef));
    if (ref == NULL) {
        *trap = VM_TRAP_R0000;
        return NULL;
    }
    atomic_init(&ref->refs, 1u);
    bc_module_init(&ref->mod);
    if (!bc_encode(src, &buf, &err) ||
        !bc_decode(buf.data, buf.len, &ref->mod, &err)) {
        bc_buffer_free(&buf);
        bc_module_destroy(&ref->mod);
        free(ref);
        *trap = VM_TRAP_R0000;
        return NULL;
    }
    bc_buffer_free(&buf);
    if (pthread_mutex_init(&ref->global_lock, NULL) != 0) {
        bc_module_destroy(&ref->mod);
        free(ref);
        *trap = VM_TRAP_R0000;
        return NULL;
    }
    ref->global_lock_init = true;
    if (ref->mod.nglobals > 0) {
        uint32_t gi;
        ref->global_vals = (Value *)calloc((size_t)ref->mod.nglobals,
                                            sizeof(Value));
        if (ref->global_vals == NULL) {
            vm_module_release(ref);
            *trap = VM_TRAP_R0000;
            return NULL;
        }
        for (gi = 0; gi < ref->mod.nglobals; gi++) {
            const BcGlobal *g = &ref->mod.globals[gi];
            Value *v = &ref->global_vals[gi];
            TypeKind gk = (g->type < ref->mod.ntypes)
                              ? (TypeKind)ref->mod.types[g->type].kind
                              : TY_VOID;
            v->type = g->type;
            if ((g->flags & BC_GLOBAL_STATIC) != 0) {
                uint64_t bits = g->init_bits;
                switch (gk) {
                case TY_BOOL: v->v.b = bits != 0; break;
                case TY_I32: v->v.i32 = (int32_t)(uint32_t)bits; break;
                case TY_I64: {
                    int64_t x;
                    memcpy(&x, &bits, sizeof(x));
                    v->v.i64 = x;
                    break;
                }
                case TY_U32: v->v.u32 = (uint32_t)bits; break;
                case TY_U64: v->v.u64 = bits; break;
                default: break;
                }
            }
        }
    }
    return ref;
}

static const BcTypeDef *vm_type(const BcModule *mod, TypeId id) {
    if ((size_t)id >= (size_t)mod->ntypes) {
        return NULL;
    }
    return &mod->types[id];
}

static TypeKind vm_kind(const BcModule *mod, TypeId id) {
    const BcTypeDef *td = vm_type(mod, id);
    if (td == NULL) {
        return TY_VOID;
    }
    return (TypeKind)td->kind;
}

static Value make_i32(int32_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_I32;
    out.v.i32 = v;
    return out;
}

static Value make_i64(int64_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_I64;
    out.v.i64 = v;
    return out;
}

static Value make_u32(uint32_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_U32;
    out.v.u32 = v;
    return out;
}

static Value make_u64(uint64_t v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_U64;
    out.v.u64 = v;
    return out;
}

static Value make_f32(float v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_F32;
    out.v.f32 = v;
    return out;
}

static Value make_f64(double v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_F64;
    out.v.f64 = v;
    return out;
}

static Value make_bool(bool v) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_BOOL;
    out.v.b = v;
    return out;
}

static Value make_str(const uint8_t *data, uint32_t len) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_STR;
    out.v.str.data = data;
    out.v.str.len = len;
    return out;
}

static Value make_agg(TypeId type, Agg *agg) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.agg = agg;
    return out;
}

static Value make_ref(TypeId type, Value *target) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.ref = target;
    return out;
}

static Value make_slice(TypeId type, Value *items, uint64_t len) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.slice.items = items;
    out.v.slice.len = len;
    return out;
}

static Value make_ptr(TypeId type, Value *base, int64_t index) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.ptr.base = base;
    out.v.ptr.index = index;
    out.v.ptr.raw_base = NULL;
    return out;
}

static Value make_raw_ptr(TypeId type, void *raw_base, int64_t index) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.ptr.base = NULL;
    out.v.ptr.index = index;
    out.v.ptr.raw_base = raw_base;
    return out;
}

typedef struct VmRawRegion {
    void *base;
    size_t size;
    struct VmRawRegion *next;
} VmRawRegion;

static pthread_mutex_t vm_raw_mu = PTHREAD_MUTEX_INITIALIZER;
static VmRawRegion *vm_raw_regions = NULL;

static void vm_raw_register(void *base, size_t size) {
    VmRawRegion *r = (VmRawRegion *)malloc(sizeof(VmRawRegion));
    if (r == NULL) {
        return;
    }
    r->base = base;
    r->size = size;
    (void)pthread_mutex_lock(&vm_raw_mu);
    r->next = vm_raw_regions;
    vm_raw_regions = r;
    (void)pthread_mutex_unlock(&vm_raw_mu);
}

static bool vm_raw_unregister(void *base) {
    VmRawRegion **pp;
    bool found = false;
    (void)pthread_mutex_lock(&vm_raw_mu);
    pp = &vm_raw_regions;
    while (*pp != NULL) {
        if ((*pp)->base == base) {
            VmRawRegion *r = *pp;
            *pp = r->next;
            free(r);
            found = true;
            break;
        }
        pp = &(*pp)->next;
    }
    (void)pthread_mutex_unlock(&vm_raw_mu);
    return found;
}

static void *vm_raw_lookup(uint64_t addr, void **out_base, int64_t *out_index) {
    VmRawRegion *r;
    bool found = false;
    (void)pthread_mutex_lock(&vm_raw_mu);
    for (r = vm_raw_regions; r != NULL; r = r->next) {
        uintptr_t b = (uintptr_t)r->base;
        if ((addr >= (uint64_t)b &&
             addr < (uint64_t)b + (uint64_t)r->size) ||
            (r->size == 0 && addr == (uint64_t)b)) {
            uint64_t off = addr - (uint64_t)b;
            if ((off % 8u) != 0u) {
                break;
            }
            *out_base = r->base;
            *out_index = (int64_t)(off / 8u);
            found = true;
            break;
        }
    }
    (void)pthread_mutex_unlock(&vm_raw_mu);
    return found ? (void *)1 : NULL;
}

static void *vm_raw_check_access(const Value *pv, size_t access_bytes,
                                 bool allow_end, TrapCode *trap) {
    VmRawRegion *r;
    uintptr_t base;
    uint64_t off;
    void *result = NULL;
    if (pv->v.ptr.raw_base == NULL) {
        *trap = VM_TRAP_R0014;
        return NULL;
    }
    if (pv->v.ptr.index < 0) {
        *trap = VM_TRAP_R0010;
        return NULL;
    }
    if (pv->v.ptr.index > INT64_MAX / 8) {
        *trap = VM_TRAP_R0002;
        return NULL;
    }
    off = (uint64_t)pv->v.ptr.index * 8u;
    (void)pthread_mutex_lock(&vm_raw_mu);
    for (r = vm_raw_regions; r != NULL; r = r->next) {
        if (r->base == pv->v.ptr.raw_base) {
            break;
        }
    }
    if (r == NULL) {
        (void)pthread_mutex_unlock(&vm_raw_mu);
        *trap = VM_TRAP_R0000;
        return NULL;
    }
    if (allow_end) {
        if (off > (uint64_t)r->size) {
            (void)pthread_mutex_unlock(&vm_raw_mu);
            *trap = VM_TRAP_R0010;
            return NULL;
        }
    } else {
        if ((uint64_t)access_bytes > (uint64_t)r->size ||
            off > (uint64_t)r->size - (uint64_t)access_bytes) {
            (void)pthread_mutex_unlock(&vm_raw_mu);
            *trap = VM_TRAP_R0010;
            return NULL;
        }
    }
    base = (uintptr_t)r->base;
    if (off > (uint64_t)(UINTPTR_MAX - base)) {
        (void)pthread_mutex_unlock(&vm_raw_mu);
        *trap = VM_TRAP_R0002;
        return NULL;
    }
    result = (void *)(base + (uintptr_t)off);
    (void)pthread_mutex_unlock(&vm_raw_mu);
    return result;
}

static Value *vm_alloc_slice_items(VmState *vm, uint64_t count,
                                   TrapCode *trap) {
    size_t bytes = 0;
    Value *items;
    VmSliceBuf *node;
    if (count == 0) {
        return NULL;
    }
    if (count > SIZE_MAX / sizeof(Value) ||
        util_mul_overflow((size_t)count, sizeof(Value), &bytes)) {
        *trap = VM_TRAP_R0013;
        return NULL;
    }
    items = (Value *)calloc(1, bytes);
    if (items == NULL) {
        *trap = VM_TRAP_R0013;
        return NULL;
    }
    node = (VmSliceBuf *)malloc(sizeof(VmSliceBuf));
    if (node == NULL) {
        free(items);
        *trap = VM_TRAP_R0013;
        return NULL;
    }
    node->items = items;
    node->next = vm->slices;
    vm->slices = node;
    return items;
}

static Value make_chan(RtChan *c) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_CHAN;
    out.v.chan = c;
    return out;
}

static Value make_mutex(RtMutex *m) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_MUTEX;
    out.v.mutex = m;
    return out;
}

static Value make_atomic(RtAtomic *a) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_ATOMIC;
    out.v.atomic = a;
    return out;
}

static Value make_thread(RtThread *t) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_THREAD;
    out.v.thread = t;
    return out;
}

static Value make_fn(TypeId type, uint32_t fn_idx) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.fn_idx = fn_idx;
    return out;
}

static Value make_buf(VmBuf *b) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = TID_BUF;
    out.v.vbuf = b;
    return out;
}

static Value make_closure(TypeId type, VmClosure *cl) {
    Value out;
    memset(&out, 0, sizeof(out));
    out.type = type;
    out.v.fn = cl;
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

static bool vm_pop_typed(VmState *vm, const Frame *fr, TypeId expect,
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

static Agg *vm_alloc_agg_head(Agg **head, TypeId type_id, uint32_t nfields,
                              TrapCode *trap) {
    size_t extra = 0;
    size_t total = 0;
    Agg *agg;
    if (util_mul_overflow((size_t)nfields, sizeof(Value), &extra) ||
        util_add_overflow(sizeof(Agg), extra, &total)) {
        *trap = VM_TRAP_R0000;
        return NULL;
    }
    agg = (Agg *)malloc(total);
    if (agg == NULL) {
        *trap = VM_TRAP_R0000;
        return NULL;
    }
    memset(agg, 0, total);
    agg->next = *head;
    agg->type_id = type_id;
    agg->nfields = nfields;
    agg->tag = 0;
    *head = agg;
    return agg;
}

static Agg *vm_alloc_agg(VmState *vm, TypeId type_id, uint32_t nfields,
                         TrapCode *trap) {
    return vm_alloc_agg_head(&vm->aggs, type_id, nfields, trap);
}

static bool vm_write_stdout(const void *data, size_t len, TrapCode *trap) {
    if (len == 0) {
        return true;
    }
    if (data == NULL || !rt_write_stdout(data, len)) {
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

static bool vm_print_f32(float v, TrapCode *trap) {
    char buf[64];
    size_t n = rt_format_f32(v, buf, sizeof(buf));
    if (n == 0) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_write_stdout(buf, n, trap);
}

static bool vm_print_f64(double v, TrapCode *trap) {
    char buf[64];
    size_t n = rt_format_f64(v, buf, sizeof(buf));
    if (n == 0) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_write_stdout(buf, n, trap);
}

static pthread_mutex_t vm_shared_mu = PTHREAD_MUTEX_INITIALIZER;
static Agg *vm_shared_head = NULL;
static VmBuf *vm_shared_bufs = NULL;
static pthread_once_t vm_shared_once = PTHREAD_ONCE_INIT;

static void vm_shared_cleanup(void) {
    Agg *n;
    VmBuf *b;
    (void)pthread_mutex_lock(&vm_shared_mu);
    n = vm_shared_head;
    b = vm_shared_bufs;
    vm_shared_head = NULL;
    vm_shared_bufs = NULL;
    (void)pthread_mutex_unlock(&vm_shared_mu);
    while (b != NULL) {
        VmBuf *next = b->next;
        free(b->items);
        free(b);
        b = next;
    }
    while (n != NULL) {
        Agg *next = n->gnext;
        free(n);
        n = next;
    }
}

static void vm_shared_register_cleanup(void) {
    (void)atexit(vm_shared_cleanup);
}

static void vm_shared_link(Agg *a) {
    (void)pthread_once(&vm_shared_once, vm_shared_register_cleanup);
    (void)pthread_mutex_lock(&vm_shared_mu);
    a->shared = true;
    a->gnext = vm_shared_head;
    vm_shared_head = a;
    (void)pthread_mutex_unlock(&vm_shared_mu);
}

static void vm_shared_link_buf(VmBuf *b) {
    (void)pthread_once(&vm_shared_once, vm_shared_register_cleanup);
    (void)pthread_mutex_lock(&vm_shared_mu);
    b->shared = true;
    b->next = vm_shared_bufs;
    vm_shared_bufs = b;
    (void)pthread_mutex_unlock(&vm_shared_mu);
}

/* A thread that wrote through a borrowed reference may have stored values it
 * created, so they must survive it. */
static void vm_share_all(VmState *vm) {
    vm->spare_bufs = NULL;
    while (vm->aggs != NULL) {
        Agg *a = vm->aggs;
        vm->aggs = a->next;
        a->next = NULL;
        vm_shared_link(a);
    }
    while (vm->bufs != NULL) {
        VmBuf *b = vm->bufs;
        vm->bufs = b->next;
        vm_shared_link_buf(b);
    }
}

static void vm_value_share_tree(VmState *vm, Value *v);

static void vm_agg_share_tree(VmState *vm, Agg *a) {
    uint32_t i;
    if (a == NULL) {
        return;
    }
    if (!a->shared) {
        Agg **pp = &vm->aggs;
        while (*pp != NULL && *pp != a) {
            pp = &(*pp)->next;
        }
        if (*pp == a) {
            *pp = a->next;
        }
        a->next = NULL;
        vm_shared_link(a);
    }
    for (i = 0; i < a->nfields; i++) {
        vm_value_share_tree(vm, &a->fields[i]);
    }
}

/* A buffer that moves to another thread leaves this thread's cleanup list,
 * together with every value stored in it. */
static void vm_buf_share_tree(VmState *vm, VmBuf *b) {
    uint32_t i;
    if (!b->shared) {
        VmBuf **pp = &vm->bufs;
        while (*pp != NULL && *pp != b) {
            pp = &(*pp)->next;
        }
        if (*pp == b) {
            *pp = b->next;
        }
        vm_shared_link_buf(b);
    }
    for (i = 0; i < b->cap; i++) {
        vm_value_share_tree(vm, &b->items[i]);
    }
}

static void vm_value_share_tree(VmState *vm, Value *v) {
    TypeKind k;
    if (v == NULL || v->type == (TypeId)TID_VOID) {
        return;
    }
    k = vm_kind(vm->mod, v->type);
    if (k == TY_BUF && v->v.vbuf != NULL) {
        vm_buf_share_tree(vm, v->v.vbuf);
    }
    if ((k == TY_STRUCT || k == TY_ENUM || k == TY_ARRAY) &&
        v->v.agg != NULL) {
        vm_agg_share_tree(vm, v->v.agg);
    }
}

static bool vm_value_clone_shared(const BcModule *mod, const Value *src,
                                  Value *dst) {
    TypeKind k;
    if (src == NULL || dst == NULL) {
        return false;
    }
    memset(dst, 0, sizeof(*dst));
    dst->type = src->type;
    k = vm_kind(mod, src->type);
    if ((k == TY_STRUCT || k == TY_ENUM || k == TY_ARRAY) &&
        src->v.agg != NULL) {
        const Agg *sa = src->v.agg;
        size_t extra = 0;
        size_t total = 0;
        Agg *na;
        uint32_t i;
        if (util_mul_overflow((size_t)sa->nfields, sizeof(Value), &extra) ||
            util_add_overflow(sizeof(Agg), extra, &total)) {
            return false;
        }
        na = (Agg *)calloc(1, total);
        if (na == NULL) {
            return false;
        }
        na->type_id = sa->type_id;
        na->tag = sa->tag;
        na->nfields = sa->nfields;
        vm_shared_link(na);
        for (i = 0; i < sa->nfields; i++) {
            if (!vm_value_clone_shared(mod, &sa->fields[i],
                                       &na->fields[i])) {
                return false;
            }
        }
        dst->v.agg = na;
        return true;
    }
    *dst = *src;
    return true;
}

static bool vm_buf_reserve(VmBuf *b, int64_t cap, TrapCode *trap) {
    Value *items;
    if (b == NULL) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    if (cap < 0) {
        *trap = VM_TRAP_R0010;
        return false;
    }
    if ((uint64_t)cap <= (uint64_t)b->cap) {
        return true;
    }
    if ((uint64_t)cap > (uint64_t)UINT32_MAX / sizeof(Value)) {
        *trap = VM_TRAP_R0013;
        return false;
    }
    items = (Value *)calloc((size_t)cap, sizeof(Value));
    if (items == NULL) {
        *trap = VM_TRAP_R0013;
        return false;
    }
    if (b->items != NULL && b->cap > 0) {
        memcpy(items, b->items, (size_t)b->cap * sizeof(Value));
    }
    free(b->items);
    b->items = items;
    b->cap = (uint32_t)cap;
    return true;
}

static bool vm_payload_prepare(VmState *vm, Value *v) {
    TypeKind k = vm_kind(vm->mod, v->type);
    if (k == TY_ARRAY && v->v.agg != NULL) {
        Value tmp;
        if (!vm_value_clone_shared(vm->mod, v, &tmp)) {
            return false;
        }
        *v = tmp;
    } else if ((k == TY_STRUCT || k == TY_ENUM) && v->v.agg != NULL) {
        vm_agg_share_tree(vm, v->v.agg);
    }
    return true;
}

static bool vm_scalar_bits_of(const Value *v, uint64_t *out) {
    if (v == NULL || out == NULL) {
        return false;
    }
    switch (v->type) {
    case TID_BOOL: *out = v->v.b ? 1u : 0u; return true;
    case TID_I32: *out = (uint64_t)(uint32_t)v->v.i32; return true;
    case TID_I64: memcpy(out, &v->v.i64, sizeof(*out)); return true;
    case TID_U32: *out = (uint64_t)v->v.u32; return true;
    case TID_U64: *out = v->v.u64; return true;
    default: return false;
    }
}

static bool vm_scalar_from_bits(TypeId t, uint64_t bits, Value *out) {
    memset(out, 0, sizeof(*out));
    out->type = t;
    switch ((TypeKind)t) {
    case TY_BOOL: out->v.b = bits != 0u; return true;
    case TY_I32: out->v.i32 = (int32_t)(uint32_t)bits; return true;
    case TY_I64: memcpy(&out->v.i64, &bits, sizeof(bits)); return true;
    case TY_U32: out->v.u32 = (uint32_t)bits; return true;
    case TY_U64: out->v.u64 = bits; return true;
    default: return false;
    }
}

static uint32_t vm_atomic_width_of(TypeId t) {
    switch ((TypeKind)t) {
    case TY_BOOL: return 8u;
    case TY_I32: case TY_U32: return 32u;
    case TY_I64: case TY_U64: return 64u;
    default: return 0u;
    }
}

static bool vm_do_builtin(VmState *vm, const Frame *fr, uint32_t bid,
                          uint64_t imm, TrapCode *trap) {
    uint32_t np = 0;
    TypeId rty = TID_VOID;
    BcBuiltinParam bp;
    Value args[4];
    uint32_t i;
    TypeId h;
    TypeId t;
    uint32_t aux;
    memset(args, 0, sizeof(args));
    if (bid >= (uint32_t)BI_COUNT ||
        !bc_builtin_shape(vm->mod, bid, imm, &np, &rty) || np > 4u) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    for (i = np; i > 0; i--) {
        TypeId want;
        if (!bc_builtin_param(vm->mod, bid, imm, i - 1u, &bp)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        want = bp.type;
        if (bp.is_ref) {
            want = bc_ref_type(vm->mod, bp.type, bp.is_mut);
            if (want == TID_INVALID) {
                *trap = VM_TRAP_R0000;
                return false;
            }
        }
        if (!vm_pop_typed(vm, fr, want, &args[i - 1u], trap)) {
            return false;
        }
    }
    h = (TypeId)BC_BUILTIN_IMM_H(imm);
    aux = BC_BUILTIN_IMM_AUX(imm);
    t = bc_builtin_is_generic_shape(bid) && bid != (uint32_t)BI_ATOMIC_FENCE_ORD
            ? bc_handle_payload(vm->mod, h) : TID_INVALID;
    switch ((BuiltinId)bid) {
    case BI_PRINT_I32:
        return vm_print_i32(args[0].v.i32, trap);
    case BI_PRINT_I64:
        return vm_print_i64(args[0].v.i64, trap);
    case BI_PRINT_U32:
        return vm_print_u32(args[0].v.u32, trap);
    case BI_PRINT_U64:
        return vm_print_u64(args[0].v.u64, trap);
    case BI_PRINT_F32:
        return vm_print_f32(args[0].v.f32, trap);
    case BI_PRINT_F64:
        return vm_print_f64(args[0].v.f64, trap);
    case BI_PRINT_STR:
        return vm_write_stdout(args[0].v.str.data,
                               args[0].v.str.len & RT_STR_LEN_MASK, trap);
    case BI_PRINT_BOOL:
        if (args[0].v.b) {
            return vm_write_stdout("true", 4, trap);
        }
        return vm_write_stdout("false", 5, trap);
    case BI_PRINT_NL:
        return vm_write_stdout("\n", 1, trap);
    case BI_CHAN_CREATE: {
        RtChan *c = rt_chan_create_typed(args[0].v.i32,
                                         (uint32_t)sizeof(Value));
        Value cv = make_chan(c);
        cv.type = h;
        return vm_push(vm, cv, trap);
    }
    case BI_CHAN_SEND:
    case BI_CHAN_TRY_SEND: {
        bool ok;
        if (args[0].v.chan == NULL ||
            !vm_payload_prepare(vm, &args[1])) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        if (bid == (uint32_t)BI_CHAN_SEND) {
            ok = rt_chan_send_bytes(args[0].v.chan, &args[1]);
        } else {
            ok = rt_chan_try_send_bytes(args[0].v.chan, &args[1]);
        }
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_CHAN_RECV:
    case BI_CHAN_TRY_RECV: {
        Value recv;
        Value *ref = args[1].v.ref;
        bool ok;
        memset(&recv, 0, sizeof(recv));
        if (args[0].v.chan == NULL || ref == NULL || ref->type != t) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        if (bid == (uint32_t)BI_CHAN_RECV) {
            ok = rt_chan_recv_bytes(args[0].v.chan, &recv);
        } else {
            ok = rt_chan_try_recv_bytes(args[0].v.chan, &recv);
        }
        if (ok) {
            if (recv.type != t) {
                *trap = VM_TRAP_R0000;
                return false;
            }
            *ref = recv;
        }
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_CHAN_CLOSE:
        if (args[0].v.chan == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_chan_close(args[0].v.chan);
        return true;
    case BI_CHAN_IS_CLOSED:
        if (args[0].v.chan == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        return vm_push(vm, make_bool(rt_chan_is_closed(args[0].v.chan)),
                       trap);
    case BI_MUTEX_CREATE: {
        RtMutex *m;
        if (h == TID_MUTEX) {
            m = rt_mutex_create();
        } else {
            if (!vm_payload_prepare(vm, &args[0])) {
                *trap = VM_TRAP_R0000;
                return false;
            }
            m = rt_mutex_create_payload(sizeof(Value), &args[0]);
        }
        {
            Value mv = make_mutex(m);
            mv.type = h;
            return vm_push(vm, mv, trap);
        }
    }
    case BI_MUTEX_LOCK:
        if (args[0].v.mutex == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_mutex_lock(args[0].v.mutex);
        return true;
    case BI_MUTEX_UNLOCK:
        if (args[0].v.mutex == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_mutex_unlock(args[0].v.mutex);
        return true;
    case BI_MUTEX_GET: {
        Value tmp;
        Value outv;
        Value *ref = args[1].v.ref;
        memset(&tmp, 0, sizeof(tmp));
        if (args[0].v.mutex == NULL || ref == NULL || ref->type != t) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_mutex_get(args[0].v.mutex, &tmp);
        if (tmp.type != t ||
            !vm_value_clone_shared(vm->mod, &tmp, &outv)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        *ref = outv;
        return true;
    }
    case BI_MUTEX_SWAP: {
        Value in = args[1];
        Value outv;
        memset(&outv, 0, sizeof(outv));
        if (args[0].v.mutex == NULL || !vm_payload_prepare(vm, &in)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_mutex_swap(args[0].v.mutex, &in, &outv);
        if (outv.type != t) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        return vm_push(vm, outv, trap);
    }
    case BI_ATOMIC_CREATE: {
        uint64_t bits;
        uint32_t width = vm_atomic_width_of(t);
        if (width == 0u || !vm_scalar_bits_of(&args[0], &bits)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        {
            Value av = make_atomic(rt_atomic_create_typed(bits, width));
            av.type = h;
            return vm_push(vm, av, trap);
        }
    }
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_LOAD_ORD: {
        uint64_t bits;
        Value outv;
        int32_t order = bid == (uint32_t)BI_ATOMIC_LOAD ? 4 : (int32_t)aux;
        if (args[0].v.atomic == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        bits = rt_atomic_load_ord(args[0].v.atomic, order);
        if (!vm_scalar_from_bits(t, bits, &outv)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        return vm_push(vm, outv, trap);
    }
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_STORE_ORD: {
        uint64_t bits;
        int32_t order = bid == (uint32_t)BI_ATOMIC_STORE ? 4 : (int32_t)aux;
        if (args[0].v.atomic == NULL ||
            !vm_scalar_bits_of(&args[1], &bits)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_atomic_store_ord(args[0].v.atomic, bits, order);
        return true;
    }
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_ADD_ORD: {
        uint64_t bits;
        uint64_t prev;
        Value outv;
        int32_t order = bid == (uint32_t)BI_ATOMIC_ADD ? 4 : (int32_t)aux;
        if (args[0].v.atomic == NULL ||
            !vm_scalar_bits_of(&args[1], &bits)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        prev = rt_atomic_add_ord(args[0].v.atomic, bits, order);
        if (!vm_scalar_from_bits(t, prev, &outv)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        return vm_push(vm, outv, trap);
    }
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_CAS_ORD: {
        uint64_t eb;
        uint64_t db;
        uint64_t prev;
        Value outv;
        int32_t order = bid == (uint32_t)BI_ATOMIC_CAS ? 4 : (int32_t)aux;
        if (args[0].v.atomic == NULL ||
            !vm_scalar_bits_of(&args[1], &eb) ||
            !vm_scalar_bits_of(&args[2], &db)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        prev = rt_atomic_cas_ord(args[0].v.atomic, eb, db, order);
        if (!vm_scalar_from_bits(t, prev, &outv)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        return vm_push(vm, outv, trap);
    }
    case BI_ATOMIC_FENCE_ORD:
        rt_atomic_fence_ord((int32_t)aux);
        return true;
    case BI_ATOMIC_WAIT: {
        uint64_t eb;
        bool ok;
        if (args[0].v.atomic == NULL ||
            !vm_scalar_bits_of(&args[1], &eb)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        ok = rt_atomic_wait(args[0].v.atomic, eb, args[2].v.i64);
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_ATOMIC_WAKE_ONE:
        if (args[0].v.atomic == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_atomic_wake_one(args[0].v.atomic);
        return true;
    case BI_ATOMIC_WAKE_ALL:
        if (args[0].v.atomic == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_atomic_wake_all(args[0].v.atomic);
        return true;
    case BI_JOIN:
    case BI_AWAIT:
        if (args[0].v.thread == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_thread_join(args[0].v.thread);
        return true;
    case BI_DETACH:
        if (args[0].v.thread == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        rt_thread_detach(args[0].v.thread);
        return true;
    case BI_TASK_CANCEL: {
        Value *ref = args[0].v.ref;
        bool ok;
        if (ref == NULL || ref->type != TID_THREAD) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        ok = rt_task_cancel(ref->v.thread);
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_TASK_CANCELLED:
        return vm_push(vm, make_bool(rt_task_cancelled()), trap);
    case BI_TASK_SLEEP_MS:
        return vm_push(vm, make_bool(rt_task_sleep_ms(args[0].v.i64)),
                       trap);
    case BI_TASK_SET_WORKERS:
        rt_task_set_workers(args[0].v.i32);
        return true;
    case BI_THREAD_YIELD:
        rt_thread_yield();
        return true;
    case BI_CLOCK_NOW_MS:
        return vm_push(vm, make_i64(rt_clock_now_ms()), trap);
    case BI_TIMER_AFTER:
        return vm_push(vm, make_i64(rt_timer_after(args[0].v.i64)), trap);
    case BI_TIMER_EXPIRED:
        return vm_push(vm,
                       make_bool(rt_timer_expired(args[0].v.i64)), trap);
    case BI_TIMER_REMAINING_MS:
        return vm_push(vm, make_i64(rt_timer_remaining_ms(args[0].v.i64)),
                       trap);
    case BI_TIMER_WAIT:
        return vm_push(vm, make_bool(rt_timer_wait(args[0].v.i64)), trap);
    case BI_TASK_AWAIT_TIMEOUT: {
        Value *ref = args[0].v.ref;
        bool ok;
        if (ref == NULL || ref->type != TID_THREAD) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        ok = rt_task_await_timeout(ref->v.thread, args[1].v.i64);
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_RAW_ALLOC: {
        void *base;
        if (args[0].v.i64 < 0 || (uint64_t)args[0].v.i64 > (uint64_t)SIZE_MAX) {
            *trap = VM_TRAP_R0013;
            return false;
        }
        base = rt_raw_alloc(args[0].v.i64);
        vm_raw_register(base, (size_t)args[0].v.i64);
        return vm_push(vm, make_raw_ptr(h, base, 0), trap);
    }
    case BI_RAW_FREE: {
        if (args[0].v.ptr.raw_base != NULL) {
            if (args[0].v.ptr.index != 0) {
                *trap = VM_TRAP_R0000;
                return false;
            }
            if (!vm_raw_unregister(args[0].v.ptr.raw_base)) {
                *trap = VM_TRAP_R0000;
                return false;
            }
            rt_raw_free(args[0].v.ptr.raw_base);
            return true;
        }
        if (args[0].v.ptr.base == NULL) {
            return true;
        }
        *trap = VM_TRAP_R0000;
        return false;
    }
    case BI_PTR_ADDR: {
        uint64_t addr = 0;
        if (args[0].v.ptr.raw_base != NULL) {
            void *ap = vm_raw_check_access(&args[0], 0u, true, trap);
            if (ap == NULL) {
                return false;
            }
            addr = (uint64_t)(uintptr_t)ap;
        } else if (args[0].v.ptr.base != NULL) {
            addr = (uint64_t)(uintptr_t)&args[0].v.ptr.base[
                args[0].v.ptr.index];
        }
        return vm_push(vm, make_u64(addr), trap);
    }
    case BI_PTR_FROM_ADDR: {
        uint64_t addr = args[0].v.u64;
        void *raw_base = NULL;
        int64_t index = 0;
        if (addr == 0u) {
            return vm_push(vm, make_raw_ptr(h, NULL, 0), trap);
        }
        if (vm_raw_lookup(addr, &raw_base, &index) == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        return vm_push(vm, make_raw_ptr(h, raw_base, index), trap);
    }
    case BI_PTR_ATOMIC_LOAD:
    case BI_PTR_ATOMIC_STORE:
    case BI_PTR_ATOMIC_CAS:
    case BI_PTR_ATOMIC_ADD: {
        void *ap;
        if (args[0].v.ptr.raw_base == NULL) {
            if (args[0].v.ptr.base == NULL) {
                *trap = VM_TRAP_R0014;
            } else {
                *trap = VM_TRAP_R0000;
            }
            return false;
        }
        ap = vm_raw_check_access(&args[0], sizeof(int64_t), false, trap);
        if (ap == NULL) {
            return false;
        }
        if (bid == (uint32_t)BI_PTR_ATOMIC_LOAD) {
            return vm_push(vm, make_i64(rt_ptr_atomic_load(ap)), trap);
        }
        if (bid == (uint32_t)BI_PTR_ATOMIC_STORE) {
            rt_ptr_atomic_store(ap, args[1].v.i64);
            return true;
        }
        if (bid == (uint32_t)BI_PTR_ATOMIC_CAS) {
            return vm_push(vm, make_i64(rt_ptr_atomic_cas(
                                     ap, args[1].v.i64, args[2].v.i64)),
                           trap);
        }
        return vm_push(vm, make_i64(rt_ptr_atomic_add(ap, args[1].v.i64)),
                       trap);
    }
    case BI_THREAD_ALLOC_SETUP:
        rt_thread_allocator_enable();
        return true;
    case BI_THREAD_ALLOC_RESET:
        rt_thread_allocator_reset();
        return true;
    case BI_THREAD_ALLOC_ACTIVE:
        return vm_push(vm, make_bool(rt_thread_allocator_active()), trap);
    case BI_THREAD_ALLOC_COUNT:
        return vm_push(vm,
                       make_i64((int64_t)rt_thread_alloc_count()), trap);
    case BI_THREAD_ALLOC_BYTES:
        return vm_push(vm,
                       make_i64((int64_t)rt_thread_alloc_bytes()), trap);
    case BI_STR_LEN:
        return vm_push(vm, make_i64((int64_t)(args[0].v.str.len &
                                              RT_STR_LEN_MASK)), trap);
    case BI_STR_BYTE:
        if (args[1].v.i64 < 0 ||
            (uint64_t)args[1].v.i64 >=
                (uint64_t)(args[0].v.str.len & RT_STR_LEN_MASK)) {
            *trap = VM_TRAP_R0011;
            return false;
        }
        return vm_push(vm, make_i32(
            (int32_t)args[0].v.str.data[(size_t)args[1].v.i64]), trap);
    case BI_STR_SLICE: {
        int64_t start = args[1].v.i64;
        int64_t count = args[2].v.i64;
        uint32_t real_len = args[0].v.str.len & RT_STR_LEN_MASK;
        const uint8_t *p = NULL;
        uint32_t n = 0;
        if (start < 0 || count < 0 ||
            (uint64_t)start > (uint64_t)real_len ||
            (uint64_t)count > (uint64_t)real_len - (uint64_t)start) {
            *trap = VM_TRAP_R0011;
            return false;
        }
        rt_str_slice(args[0].v.str.data, args[0].v.str.len, start, count,
                     &p, &n);
        return vm_push(vm, make_str(p, n), trap);
    }
    case BI_STR_CONCAT: {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        if ((uint64_t)(args[0].v.str.len & RT_STR_LEN_MASK) +
                (uint64_t)(args[1].v.str.len & RT_STR_LEN_MASK) >
            65535u) {
            *trap = VM_TRAP_R0013;
            return false;
        }
        rt_str_concat(args[0].v.str.data, args[0].v.str.len,
                      args[1].v.str.data, args[1].v.str.len, &p, &n);
        return vm_push(vm, make_str(p, n), trap);
    }
    case BI_STR_EQ:
        return vm_push(vm, make_bool(rt_str_eq(
            args[0].v.str.data, args[0].v.str.len,
            args[1].v.str.data, args[1].v.str.len)), trap);
    case BI_ASSERT:
        if (!args[0].v.b) {
            *trap = VM_TRAP_R0012;
            return false;
        }
        return true;
    case BI_BUF_NEW: {
        VmBuf *b = vm->spare_bufs;
        if (b != NULL) {
            vm->spare_bufs = b->spare;
            return vm_push(vm, make_buf(b), trap);
        }
        b = (VmBuf *)calloc(1, sizeof(VmBuf));
        if (b == NULL) {
            *trap = VM_TRAP_R0013;
            return false;
        }
        b->next = vm->bufs;
        vm->bufs = b;
        return vm_push(vm, make_buf(b), trap);
    }
    case BI_BUF_RESERVE:
        return vm_buf_reserve(args[0].v.vbuf, args[1].v.i64, trap);
    case BI_BUF_FREE: {
        VmBuf *b = args[0].v.vbuf;
        if (b != NULL) {
            free(b->items);
            b->items = NULL;
            b->cap = 0;
            if (imm != 0 && !b->shared) {
                b->spare = vm->spare_bufs;
                vm->spare_bufs = b;
            }
        }
        return true;
    }
    case BI_SLOT_LOAD:
    case BI_SLOT_STORE:
    case BI_SLOT_GET_OPT:
    case BI_SLOT_TRY_PUSH:
        *trap = VM_TRAP_R0000;
        return false;
    case BI_EPRINT_STR:
        (void)rt_write_stderr(args[0].v.str.data,
                              args[0].v.str.len & RT_STR_LEN_MASK);
        return true;
    case BI_EPRINT_NL:
        (void)rt_write_stderr("\n", 1);
        return true;
    case BI_FS_READ_FILE: {
        const uint8_t *data = NULL;
        uint32_t len = 0;
        Value *ref = args[1].v.ref;
        const BcTypeDef *td = vm_type(vm->mod, args[1].type);
        bool ok;
        if (td == NULL || td->base != TID_STR || ref == NULL ||
            ref->type != TID_STR) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        ok = rt_fs_read_file(args[0].v.str.data, args[0].v.str.len,
                             &data, &len);
        if (ok) {
            *ref = make_str(data, len);
        }
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_FS_WRITE_FILE: {
        bool ok = rt_fs_write_file(args[0].v.str.data, args[0].v.str.len,
                                   args[1].v.str.data, args[1].v.str.len);
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_FS_EXISTS: {
        bool ok = rt_fs_exists(args[0].v.str.data, args[0].v.str.len);
        return vm_push(vm, make_bool(ok), trap);
    }
    case BI_ARG_COUNT:
        return vm_push(vm, make_i32(rt_arg_count()), trap);
    case BI_ARG_AT: {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        rt_arg_at(args[0].v.i32, &p, &n);
        return vm_push(vm, make_str(p, n), trap);
    }
    case BI_SLICE_LEN:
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
    if (!vm_pop_typed(vm, fr, TID_I32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_I32, &lv, trap)) {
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
    case BC_AND_I32:
        res = (int32_t)((uint32_t)a & (uint32_t)b);
        break;
    case BC_OR_I32:
        res = (int32_t)((uint32_t)a | (uint32_t)b);
        break;
    case BC_XOR_I32:
        res = (int32_t)((uint32_t)a ^ (uint32_t)b);
        break;
    case BC_SHL_I32:
        if (b < 0 || b >= 32) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = (int32_t)((uint32_t)a << (uint32_t)b);
        break;
    case BC_SHR_I32: {
        uint32_t u = (uint32_t)a;
        uint32_t k;
        if (b < 0 || b >= 32) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        k = (uint32_t)b;
        if (k == 0u) {
            res = (int32_t)u;
        } else if ((u >> 31) != 0u) {
            res = (int32_t)((u >> k) | (UINT32_MAX << (32u - k)));
        } else {
            res = (int32_t)(u >> k);
        }
        break;
    }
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
    if (!vm_pop_typed(vm, fr, TID_I64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_I64, &lv, trap)) {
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
    case BC_AND_I64:
        res = (int64_t)((uint64_t)a & (uint64_t)b);
        break;
    case BC_OR_I64:
        res = (int64_t)((uint64_t)a | (uint64_t)b);
        break;
    case BC_XOR_I64:
        res = (int64_t)((uint64_t)a ^ (uint64_t)b);
        break;
    case BC_SHL_I64:
        if (b < 0 || b >= 64) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = (int64_t)((uint64_t)a << (uint32_t)b);
        break;
    case BC_SHR_I64: {
        uint64_t u = (uint64_t)a;
        uint32_t k;
        if (b < 0 || b >= 64) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        k = (uint32_t)b;
        if (k == 0u) {
            res = (int64_t)u;
        } else if ((u >> 63) != 0u) {
            res = (int64_t)((u >> k) | (UINT64_MAX << (64u - k)));
        } else {
            res = (int64_t)(u >> k);
        }
        break;
    }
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
    if (!vm_pop_typed(vm, fr, TID_U32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_U32, &lv, trap)) {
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
    case BC_AND_U32:
        res = a & b;
        break;
    case BC_OR_U32:
        res = a | b;
        break;
    case BC_XOR_U32:
        res = a ^ b;
        break;
    case BC_SHL_U32:
        if (b >= 32u) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = (uint32_t)(a << b);
        break;
    case BC_SHR_U32:
        if (b >= 32u) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a >> b;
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
    if (!vm_pop_typed(vm, fr, TID_U64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_U64, &lv, trap)) {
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
    case BC_AND_U64:
        res = a & b;
        break;
    case BC_OR_U64:
        res = a | b;
        break;
    case BC_XOR_U64:
        res = a ^ b;
        break;
    case BC_SHL_U64:
        if (b >= 64u) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a << b;
        break;
    case BC_SHR_U64:
        if (b >= 64u) {
            *trap = VM_TRAP_R0002;
            return false;
        }
        res = a >> b;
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
    if (!vm_pop_typed(vm, fr, TID_I32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_I32, &lv, trap)) {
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
    if (!vm_pop_typed(vm, fr, TID_I64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_I64, &lv, trap)) {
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
    if (!vm_pop_typed(vm, fr, TID_U32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_U32, &lv, trap)) {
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
    if (!vm_pop_typed(vm, fr, TID_U64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_U64, &lv, trap)) {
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
    if (!vm_pop_typed(vm, fr, TID_BOOL, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_BOOL, &lv, trap)) {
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

static bool vm_cmp_str(VmState *vm, const Frame *fr, BcOp op,
                       TrapCode *trap) {
    Value lv;
    Value rv;
    int32_t cmp;
    bool res;
    if (!vm_pop_typed(vm, fr, TID_STR, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_STR, &lv, trap)) {
        return false;
    }
    cmp = rt_str_cmp(lv.v.str.data, lv.v.str.len,
                     rv.v.str.data, rv.v.str.len);
    switch (op) {
    case BC_LT_STR: res = cmp < 0; break;
    case BC_LE_STR: res = cmp <= 0; break;
    case BC_GT_STR: res = cmp > 0; break;
    case BC_GE_STR: res = cmp >= 0; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_neg_signed32(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    int32_t a;
    if (!vm_pop_typed(vm, fr, TID_I32, &v, trap)) {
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
    if (!vm_pop_typed(vm, fr, TID_I64, &v, trap)) {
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
    if (!vm_pop_typed(vm, fr, TID_BOOL, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_bool(!v.v.b), trap);
}

static bool vm_bitnot_i32(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TID_I32, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_i32((int32_t)(~(uint32_t)v.v.i32)), trap);
}

static bool vm_bitnot_i64(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TID_I64, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_i64((int64_t)(~(uint64_t)v.v.i64)), trap);
}

static bool vm_bitnot_u32(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TID_U32, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_u32(~v.v.u32), trap);
}

static bool vm_bitnot_u64(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TID_U64, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_u64(~v.v.u64), trap);
}

static bool vm_arith_float32(VmState *vm, const Frame *fr, BcOp op,
                             TrapCode *trap) {
    Value lv;
    Value rv;
    float a;
    float b;
    float r;
    if (!vm_pop_typed(vm, fr, TID_F32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_F32, &lv, trap)) {
        return false;
    }
    a = lv.v.f32;
    b = rv.v.f32;
    if (op == BC_ADD_F32) {
        r = rt_add_f32(a, b);
    } else if (op == BC_SUB_F32) {
        r = rt_sub_f32(a, b);
    } else if (op == BC_MUL_F32) {
        r = rt_mul_f32(a, b);
    } else if (op == BC_DIV_F32) {
        r = rt_div_f32(a, b);
    } else {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_f32(r), trap);
}

static bool vm_arith_float64(VmState *vm, const Frame *fr, BcOp op,
                             TrapCode *trap) {
    Value lv;
    Value rv;
    double a;
    double b;
    double r;
    if (!vm_pop_typed(vm, fr, TID_F64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_F64, &lv, trap)) {
        return false;
    }
    a = lv.v.f64;
    b = rv.v.f64;
    if (op == BC_ADD_F64) {
        r = rt_add_f64(a, b);
    } else if (op == BC_SUB_F64) {
        r = rt_sub_f64(a, b);
    } else if (op == BC_MUL_F64) {
        r = rt_mul_f64(a, b);
    } else if (op == BC_DIV_F64) {
        r = rt_div_f64(a, b);
    } else {
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_f64(r), trap);
}

static bool vm_cmp_float32(VmState *vm, const Frame *fr, BcOp op,
                           TrapCode *trap) {
    Value lv;
    Value rv;
    float a;
    float b;
    bool res;
    if (!vm_pop_typed(vm, fr, TID_F32, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_F32, &lv, trap)) {
        return false;
    }
    a = lv.v.f32;
    b = rv.v.f32;
    switch (op) {
    case BC_EQ_F32: res = a == b; break;
    case BC_NE_F32: res = a != b; break;
    case BC_LT_F32: res = a < b; break;
    case BC_LE_F32: res = a <= b; break;
    case BC_GT_F32: res = a > b; break;
    case BC_GE_F32: res = a >= b; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_cmp_float64(VmState *vm, const Frame *fr, BcOp op,
                           TrapCode *trap) {
    Value lv;
    Value rv;
    double a;
    double b;
    bool res;
    if (!vm_pop_typed(vm, fr, TID_F64, &rv, trap) ||
        !vm_pop_typed(vm, fr, TID_F64, &lv, trap)) {
        return false;
    }
    a = lv.v.f64;
    b = rv.v.f64;
    switch (op) {
    case BC_EQ_F64: res = a == b; break;
    case BC_NE_F64: res = a != b; break;
    case BC_LT_F64: res = a < b; break;
    case BC_LE_F64: res = a <= b; break;
    case BC_GT_F64: res = a > b; break;
    case BC_GE_F64: res = a >= b; break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    return vm_push(vm, make_bool(res), trap);
}

static bool vm_neg_float32(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TID_F32, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_f32(rt_neg_f32(v.v.f32)), trap);
}

static bool vm_neg_float64(VmState *vm, const Frame *fr, TrapCode *trap) {
    Value v;
    if (!vm_pop_typed(vm, fr, TID_F64, &v, trap)) {
        return false;
    }
    return vm_push(vm, make_f64(rt_neg_f64(v.v.f64)), trap);
}

static bool vm_cast(VmState *vm, const Frame *fr, TypeId target,
                    TrapCode *trap) {
    Value v;
    uint64_t raw = 0;
    TypeKind tk;
    TypeKind sk;
    if (!vm_pop_any(vm, fr, &v, trap)) {
        return false;
    }
    sk = vm_kind(vm->mod, v.type);
    tk = vm_kind(vm->mod, target);
    if (tk == TY_PTR || tk == TY_PTR_MUT) {
        const BcTypeDef *std = vm_type(vm->mod, v.type);
        const BcTypeDef *dtd = vm_type(vm->mod, target);
        Value out;
        if (std == NULL || dtd == NULL) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        if (!(sk == TY_REF_SHARED || sk == TY_REF_MUT ||
              sk == TY_SLICE_SHARED || sk == TY_SLICE_MUT ||
              sk == TY_PTR || sk == TY_PTR_MUT)) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        if (sk != TY_PTR && sk != TY_PTR_MUT && std->base != dtd->base) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        memset(&out, 0, sizeof(out));
        out.type = target;
        if (sk == TY_REF_SHARED || sk == TY_REF_MUT) {
            out.v.ptr.base = v.v.ref;
            out.v.ptr.index = 0;
        } else if (sk == TY_SLICE_SHARED || sk == TY_SLICE_MUT) {
            out.v.ptr.base = v.v.slice.items;
            out.v.ptr.index = 0;
        } else {
            out.v.ptr = v.v.ptr;
        }
        return vm_push(vm, out, trap);
    }
    if (typekind_is_shared_reborrow(sk, tk)) {
        v.type = target;
        return vm_push(vm, v, trap);
    }
    if (sk == TY_F32) {
        float f = v.v.f32;
        if (tk == TY_F32) return vm_push(vm, make_f32(f), trap);
        if (tk == TY_F64) {
            return vm_push(vm, make_f64(rt_f64_from_f32(f)), trap);
        }
        if (tk == TY_I32) {
            return vm_push(vm, make_i32(rt_f32_to_i32(f)), trap);
        }
        if (tk == TY_U32) {
            return vm_push(vm, make_u32(rt_f32_to_u32(f)), trap);
        }
        if (tk == TY_I64) {
            return vm_push(vm, make_i64(rt_f32_to_i64(f)), trap);
        }
        if (tk == TY_U64) {
            return vm_push(vm, make_u64(rt_f32_to_u64(f)), trap);
        }
        *trap = VM_TRAP_R0000;
        return false;
    }
    if (sk == TY_F64) {
        double d = v.v.f64;
        if (tk == TY_F64) return vm_push(vm, make_f64(d), trap);
        if (tk == TY_F32) {
            return vm_push(vm, make_f32(rt_f32_from_f64(d)), trap);
        }
        if (tk == TY_I32) {
            return vm_push(vm, make_i32(rt_f64_to_i32(d)), trap);
        }
        if (tk == TY_U32) {
            return vm_push(vm, make_u32(rt_f64_to_u32(d)), trap);
        }
        if (tk == TY_I64) {
            return vm_push(vm, make_i64(rt_f64_to_i64(d)), trap);
        }
        if (tk == TY_U64) {
            return vm_push(vm, make_u64(rt_f64_to_u64(d)), trap);
        }
        *trap = VM_TRAP_R0000;
        return false;
    }
    switch (sk) {
    case TY_BOOL:
        raw = v.v.b ? 1u : 0u;
        break;
    case TY_I32:
        raw = (uint64_t)(int64_t)v.v.i32;
        break;
    case TY_I64: {
        int64_t s = v.v.i64;
        memcpy(&raw, &s, sizeof(raw));
        break;
    }
    case TY_U32:
        raw = (uint64_t)v.v.u32;
        break;
    case TY_U64:
        raw = v.v.u64;
        break;
    default:
        *trap = VM_TRAP_R0000;
        return false;
    }
    if (tk == TY_F32 || tk == TY_F64) {
        bool is32 = (tk == TY_F32);
        float fv;
        double dv;
        switch (sk) {
        case TY_BOOL:
            fv = v.v.b ? 1.0f : 0.0f;
            dv = v.v.b ? 1.0 : 0.0;
            break;
        case TY_I32:
            fv = rt_f32_from_i32(v.v.i32);
            dv = rt_f64_from_i32(v.v.i32);
            break;
        case TY_I64:
            fv = rt_f32_from_i64(v.v.i64);
            dv = rt_f64_from_i64(v.v.i64);
            break;
        case TY_U32:
            fv = rt_f32_from_u32(v.v.u32);
            dv = rt_f64_from_u32(v.v.u32);
            break;
        default:
            fv = rt_f32_from_u64(v.v.u64);
            dv = rt_f64_from_u64(v.v.u64);
            break;
        }
        return vm_push(vm, is32 ? make_f32(fv) : make_f64(dv), trap);
    }
    if (tk == TY_I32) {
        uint32_t low = (uint32_t)(raw & UINT32_MAX);
        int32_t s;
        memcpy(&s, &low, sizeof(s));
        return vm_push(vm, make_i32(s), trap);
    }
    if (tk == TY_I64) {
        int64_t s;
        memcpy(&s, &raw, sizeof(s));
        return vm_push(vm, make_i64(s), trap);
    }
    if (tk == TY_U32) {
        return vm_push(vm, make_u32((uint32_t)(raw & UINT32_MAX)), trap);
    }
    if (tk == TY_U64) {
        return vm_push(vm, make_u64(raw), trap);
    }
    *trap = VM_TRAP_R0000;
    return false;
}

static bool vm_struct_new(VmState *vm, const Frame *fr, uint32_t type_id,
                          TrapCode *trap) {
    const BcTypeDef *td = vm_type(vm->mod, (TypeId)type_id);
    Agg *agg;
    uint32_t i;
    if (td == NULL || td->kind != (uint32_t)TY_STRUCT) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    agg = vm_alloc_agg(vm, (TypeId)type_id, td->nfields, trap);
    if (agg == NULL) {
        return false;
    }
    for (i = td->nfields; i > 0; i--) {
        Value fv;
        if (!vm_pop_typed(vm, fr, td->field_types[i - 1u], &fv, trap)) {
            return false;
        }
        agg->fields[i - 1u] = fv;
    }
    return vm_push(vm, make_agg((TypeId)type_id, agg), trap);
}

static bool vm_enum_new(VmState *vm, const Frame *fr, uint32_t type_id,
                        uint64_t imm, TrapCode *trap) {
    const BcTypeDef *td = vm_type(vm->mod, (TypeId)type_id);
    uint32_t variant = (uint32_t)(imm & UINT32_MAX);
    uint32_t nargs = (uint32_t)(imm >> 32);
    const BcVariantDef *vd;
    Agg *agg;
    uint32_t i;
    if (td == NULL || td->kind != (uint32_t)TY_ENUM ||
        variant >= td->nvariants) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    vd = &td->variants[variant];
    if (nargs != vd->nfields) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    agg = vm_alloc_agg(vm, (TypeId)type_id, nargs, trap);
    if (agg == NULL) {
        return false;
    }
    agg->tag = variant;
    for (i = nargs; i > 0; i--) {
        Value pv;
        if (!vm_pop_typed(vm, fr, vd->field_types[i - 1u], &pv, trap)) {
            return false;
        }
        agg->fields[i - 1u] = pv;
    }
    return vm_push(vm, make_agg((TypeId)type_id, agg), trap);
}

static void vm_exc_capture(VmState *vm) {
    const BcModule *module = vm->mod;
    RtExcFrame rf[RT_EXC_MAX_FRAMES];
    uint32_t total = (uint32_t)vm->depth;
    uint32_t n = 0;
    uint32_t i;
    for (i = 0; i < total && n < RT_EXC_MAX_FRAMES; i++) {
        uint32_t fi = total - 1u - i;
        Frame *f = &vm->frames[fi];
        const BcFunction *bfn = NULL;
        uint32_t show_pc = 0;
        uint32_t flen = 0;
        if (f->func_idx < module->nfuncs) {
            bfn = &module->funcs[f->func_idx];
        }
        if (fi == total - 1u) {
            show_pc = vm->cur_pc;
        } else if (f->pc > 0u) {
            show_pc = f->pc - 1u;
        }
        memset(&rf[n], 0, sizeof(rf[n]));
        rf[n].file = vm->source_path;
        if (bfn != NULL) {
            flen = bfn->name_len;
            if (flen > sizeof(rf[n].func) - 1u) {
                flen = (uint32_t)(sizeof(rf[n].func) - 1u);
            }
            memcpy(rf[n].func, bfn->name, (size_t)flen);
            rf[n].func_len = flen;
            if (show_pc < bfn->code_len) {
                rf[n].line = bfn->code[show_pc].line;
                rf[n].col = bfn->code[show_pc].col;
            }
        }
        n++;
    }
    rt_exc_set_frames(rf, n, total);
}

static VmResult vm_exec(VmState *vmp, bool require_i32);

static bool vm_clone_value_head(VmState *vm, Agg **head, const Value *src,
                                Value *out, TrapCode *trap) {
    if (src->type == TID_STR) {
        *out = *src;
        return true;
    }
    {
        const BcTypeDef *td = vm_type(vm->mod, src->type);
        if (td != NULL && (td->kind == (uint32_t)TY_STRUCT ||
                           td->kind == (uint32_t)TY_ENUM ||
                           td->kind == (uint32_t)TY_ARRAY)) {
            Agg *agg;
            uint32_t k;
            if (src->v.agg == NULL) {
                *trap = VM_TRAP_R0000;
                return false;
            }
            agg = vm_alloc_agg_head(head, src->type, src->v.agg->nfields,
                                    trap);
            if (agg == NULL) {
                return false;
            }
            agg->tag = src->v.agg->tag;
            for (k = 0; k < agg->nfields; k++) {
                if (!vm_clone_value_head(vm, head, &src->v.agg->fields[k],
                                         &agg->fields[k], trap)) {
                    return false;
                }
            }
            memset(out, 0, sizeof(*out));
            out->type = src->type;
            out->v.agg = agg;
            return true;
        }
    }
    *out = *src;
    return true;
}

static bool vm_clone_value(VmState *vm, const Value *src, Value *out,
                           TrapCode *trap) {
    return vm_clone_value_head(vm, &vm->aggs, src, out, trap);
}

typedef struct VmSpawnCtx {
    const BcModule *mod;
    VmModuleRef *ref;
    const char *source_path;
    uint32_t func_idx;
    uint32_t nargs;
    Value args[];
} VmSpawnCtx;

static RtTrap vm_rt_trap(TrapCode trap) {
    switch (trap) {
    case VM_TRAP_R0001_DIV: return RT_TRAP_R0001_DIV;
    case VM_TRAP_R0001_MOD: return RT_TRAP_R0001_MOD;
    case VM_TRAP_R0002: return RT_TRAP_R0002;
    case VM_TRAP_R0003: return RT_TRAP_R0003;
    case VM_TRAP_R0004: return RT_TRAP_R0004;
    case VM_TRAP_R0005: return RT_TRAP_R0005;
    case VM_TRAP_R0006: return RT_TRAP_R0006;
    case VM_TRAP_R0007: return RT_TRAP_R0007;
    case VM_TRAP_R0008: return RT_TRAP_R0008;
    case VM_TRAP_R0009: return RT_TRAP_R0009;
    case VM_TRAP_R0010: return RT_TRAP_R0010;
    case VM_TRAP_R0011: return RT_TRAP_R0011;
    case VM_TRAP_R0012: return RT_TRAP_R0012;
    case VM_TRAP_R0013: return RT_TRAP_R0013;
    case VM_TRAP_R0014: return RT_TRAP_R0014;
    case VM_TRAP_R0015: return RT_TRAP_R0015;
    case VM_TRAP_R0000:
    case VM_TRAP_NONE:
    default:
        return RT_TRAP_R0000;
    }
}

static void vm_cleanup(VmState *vm);

static bool vm_tls_init(VmState *vm) {
    const BcModule *mod = vm->mod;
    uint32_t gi;
    if (mod == NULL || mod->nglobals == 0) {
        return true;
    }
    vm->tls_vals = (Value *)calloc((size_t)mod->nglobals, sizeof(Value));
    if (vm->tls_vals == NULL) {
        return false;
    }
    for (gi = 0; gi < mod->nglobals; gi++) {
        const BcGlobal *g = &mod->globals[gi];
        TypeKind gk = (g->type < mod->ntypes)
                          ? (TypeKind)mod->types[g->type].kind
                          : TY_VOID;
        Value *v = &vm->tls_vals[gi];
        v->type = g->type;
        if ((g->flags & BC_GLOBAL_STATIC) != 0) {
            uint64_t bits = g->init_bits;
            switch (gk) {
            case TY_BOOL: v->v.b = bits != 0; break;
            case TY_I32: v->v.i32 = (int32_t)(uint32_t)bits; break;
            case TY_I64: {
                int64_t x;
                memcpy(&x, &bits, sizeof(x));
                v->v.i64 = x;
                break;
            }
            case TY_U32: v->v.u32 = (uint32_t)bits; break;
            case TY_U64: v->v.u64 = bits; break;
            default: break;
            }
        }
    }
    return true;
}

static void vm_thread_entry(void *p) {
    VmSpawnCtx *ctx = (VmSpawnCtx *)p;
    VmState *vm = (VmState *)calloc(1, sizeof(VmState));
    const BcFunction *fn;
    Value *locals = NULL;
    uint32_t k;
    VmResult r;
    TrapCode trap = VM_TRAP_NONE;
    if (vm == NULL) {
        rt_trap(RT_TRAP_R0000);
    }
    vm->mod = ctx->mod;
    vm->mod_ref = ctx->ref;
    vm->source_path = ctx->source_path;
    vm->frames = (Frame *)calloc(VM_MAX_CALL_DEPTH, sizeof(Frame));
    vm->stack = (Value *)calloc(VM_INITIAL_STACK, sizeof(Value));
    if (vm->frames == NULL || vm->stack == NULL) {
        free(vm->frames);
        free(vm->stack);
        free(vm);
        rt_trap(RT_TRAP_R0000);
    }
    vm->stack_cap = VM_INITIAL_STACK;
    if (!vm_tls_init(vm)) {
        rt_trap(RT_TRAP_R0000);
    }
    fn = &ctx->mod->funcs[ctx->func_idx];
    if (fn->nparams > fn->local_count) {
        rt_trap(RT_TRAP_R0000);
    }
    if (fn->local_count > 0) {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)fn->local_count, sizeof(Value),
                              &bytes)) {
            rt_trap(RT_TRAP_R0000);
        }
        locals = (Value *)calloc(1, bytes);
        if (locals == NULL) {
            rt_trap(RT_TRAP_R0000);
        }
        for (k = 0; k < fn->local_count; k++) {
            locals[k].type = fn->local_types[k];
        }
    }
    for (k = 0; k < fn->nparams; k++) {
        if (!vm_clone_value(vm, &ctx->args[k], &locals[k], &trap)) {
            vm->frames[0].locals = locals;
            vm->depth = 0;
            rt_trap(RT_TRAP_R0000);
        }
    }
    vm->frames[0].func_idx = ctx->func_idx;
    vm->frames[0].pc = 0;
    vm->frames[0].base = 0;
    vm->frames[0].locals = locals;
    vm->frames[0].local_count = fn->local_count;
    vm->depth = 1;
    vm->thread_entry = true;
    r = vm_exec(vm, false);
    for (k = 0; k < fn->nparams; k++) {
        if (vm_kind(vm->mod, fn->local_types[k]) == TY_REF_MUT) {
            vm_share_all(vm);
            break;
        }
    }
    vm_cleanup(vm);
    free(vm);
    vm_module_release(ctx->ref);
    free(ctx);
    if (r.trapped) {
        _Exit(101);
    }
}

static void vm_spawn_ctx_discard(VmSpawnCtx *ctx, uint32_t copied) {
    (void)copied;
    vm_module_release(ctx->ref);
    free(ctx);
}

static bool vm_do_spawn(VmState *vm, const Frame *fr, const BcInstr *ins,
                        TrapCode *trap) {
    const BcFunction *callee;
    Value *args;
    VmSpawnCtx *ctx;
    uint32_t nargs = (uint32_t)(ins->imm & BC_SPAWN_NARGS_MASK);
    bool is_async = (ins->imm & BC_SPAWN_ASYNC_FLAG) != 0;
    uint32_t k;
    RtThread *th;
    size_t bytes = 0;
    if (ins->operand >= vm->mod->nfuncs || nargs > 255u) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    callee = &vm->mod->funcs[ins->operand];
    if ((callee->flags & BC_FUNC_EXTERN) != 0 ||
        callee->ret_type != TID_VOID || nargs != callee->nparams ||
        vm->sp < fr->base || (size_t)nargs > vm->sp - fr->base) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    args = &vm->stack[vm->sp - (size_t)nargs];
    for (k = 0; k < nargs; k++) {
        TypeKind pk = vm_kind(vm->mod, callee->local_types[k]);
        if (args[k].type != callee->local_types[k] ||
            pk == TY_SLICE_SHARED || pk == TY_SLICE_MUT ||
            pk == TY_PTR || pk == TY_PTR_MUT ||
            (is_async && (pk == TY_REF_SHARED || pk == TY_REF_MUT)) ||
            pk == TY_THREAD || pk == TY_VOID) {
            *trap = VM_TRAP_R0000;
            return false;
        }
    }
    if (util_add_overflow(sizeof(VmSpawnCtx),
                          (size_t)nargs * sizeof(Value), &bytes)) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    ctx = (VmSpawnCtx *)malloc(bytes);
    if (ctx == NULL) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    ctx->mod = vm->mod;
    ctx->ref = vm_module_retain(vm->mod_ref);
    ctx->source_path = vm->source_path;
    ctx->func_idx = ins->operand;
    ctx->nargs = nargs;
    for (k = 0; k < nargs; k++) {
        TypeKind ak = vm_kind(vm->mod, args[k].type);
        if ((ak == TY_STRUCT || ak == TY_ENUM || ak == TY_ARRAY) &&
            args[k].v.agg != NULL) {
            if (!vm_value_clone_shared(vm->mod, &args[k], &ctx->args[k])) {
                vm_spawn_ctx_discard(ctx, k);
                *trap = VM_TRAP_R0000;
                return false;
            }
            /* Buffers inside are moved, not cloned. */
            vm_value_share_tree(vm, &ctx->args[k]);
        } else {
            ctx->args[k] = args[k];
        }
    }
    vm->sp -= (size_t)nargs;
    th = is_async ? rt_task_spawn(vm_thread_entry, ctx)
                  : rt_thread_spawn(vm_thread_entry, ctx);
    if (!vm_push(vm, make_thread(th), trap)) {
        return false;
    }
    return true;
}

static bool vm_global_load(VmState *vm, uint32_t idx, Value *out,
                           TrapCode *trap) {
    const BcModule *mod = vm->mod;
    const BcGlobal *g;
    TypeKind k;
    Value *cell;
    if (mod == NULL || idx >= mod->nglobals || vm->mod_ref == NULL ||
        vm->mod_ref->global_vals == NULL) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    g = &mod->globals[idx];
    if ((g->flags & BC_GLOBAL_TLS) != 0) {
        if (vm->tls_vals == NULL || vm->tls_vals[idx].type != g->type) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        *out = vm->tls_vals[idx];
        return true;
    }
    cell = &vm->mod_ref->global_vals[idx];
    k = vm_kind(mod, g->type);
    if (cell->type != g->type) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
        switch (k) {
        case TY_BOOL: {
            bool b = __atomic_load_n(&cell->v.b, __ATOMIC_SEQ_CST);
            *out = make_bool(b);
            return true;
        }
        case TY_I32: {
            int32_t x = __atomic_load_n(&cell->v.i32, __ATOMIC_SEQ_CST);
            *out = make_i32(x);
            return true;
        }
        case TY_I64: {
            int64_t x = __atomic_load_n(&cell->v.i64, __ATOMIC_SEQ_CST);
            *out = make_i64(x);
            return true;
        }
        case TY_U32: {
            uint32_t x = __atomic_load_n(&cell->v.u32, __ATOMIC_SEQ_CST);
            *out = make_u32(x);
            return true;
        }
        case TY_U64: {
            uint64_t x = __atomic_load_n(&cell->v.u64, __ATOMIC_SEQ_CST);
            *out = make_u64(x);
            return true;
        }
        case TY_F32: {
            uint32_t bits = 0;
            float f;
            __atomic_load((const uint32_t *)(const void *)&cell->v.f32,
                          &bits, __ATOMIC_SEQ_CST);
            memcpy(&f, &bits, sizeof(f));
            *out = make_f32(f);
            return true;
        }
        case TY_F64: {
            uint64_t bits = 0;
            double d;
            __atomic_load((const uint64_t *)(const void *)&cell->v.f64,
                          &bits, __ATOMIC_SEQ_CST);
            memcpy(&d, &bits, sizeof(d));
            *out = make_f64(d);
            return true;
        }
        default:
            *trap = VM_TRAP_R0000;
            return false;
        }
    }
    {
        Value snap;
        if (pthread_mutex_lock(&vm->mod_ref->global_lock) != 0) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        snap = *cell;
        (void)pthread_mutex_unlock(&vm->mod_ref->global_lock);
        if (!vm_clone_value(vm, &snap, out, trap) || out->type != g->type) {
            if (*trap == VM_TRAP_NONE) {
                *trap = VM_TRAP_R0000;
            }
            return false;
        }
    }
    return true;
}

static bool vm_global_store(VmState *vm, const Frame *fr, uint32_t idx,
                            TrapCode *trap) {
    const BcModule *mod = vm->mod;
    const BcGlobal *g;
    TypeKind k;
    Value *cell;
    Value val;
    if (mod == NULL || idx >= mod->nglobals || vm->mod_ref == NULL ||
        vm->mod_ref->global_vals == NULL) {
        *trap = VM_TRAP_R0000;
        return false;
    }
    g = &mod->globals[idx];
    if (!vm_pop_typed(vm, fr, g->type, &val, trap)) {
        return false;
    }
    if ((g->flags & BC_GLOBAL_TLS) != 0) {
        if (vm->tls_vals == NULL || vm->tls_vals[idx].type != g->type) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        vm->tls_vals[idx] = val;
        vm->tls_vals[idx].type = g->type;
        return true;
    }
    cell = &vm->mod_ref->global_vals[idx];
    k = vm_kind(mod, g->type);
    if ((g->flags & BC_GLOBAL_ATOMIC) != 0) {
        switch (k) {
        case TY_BOOL:
            __atomic_store_n(&cell->v.b, val.v.b, __ATOMIC_SEQ_CST);
            return true;
        case TY_I32:
            __atomic_store_n(&cell->v.i32, val.v.i32, __ATOMIC_SEQ_CST);
            return true;
        case TY_I64:
            __atomic_store_n(&cell->v.i64, val.v.i64, __ATOMIC_SEQ_CST);
            return true;
        case TY_U32:
            __atomic_store_n(&cell->v.u32, val.v.u32, __ATOMIC_SEQ_CST);
            return true;
        case TY_U64:
            __atomic_store_n(&cell->v.u64, val.v.u64, __ATOMIC_SEQ_CST);
            return true;
        case TY_F32: {
            uint32_t bits;
            memcpy(&bits, &val.v.f32, sizeof(bits));
            __atomic_store((uint32_t *)(void *)&cell->v.f32, &bits,
                           __ATOMIC_SEQ_CST);
            return true;
        }
        case TY_F64: {
            uint64_t bits;
            memcpy(&bits, &val.v.f64, sizeof(bits));
            __atomic_store((uint64_t *)(void *)&cell->v.f64, &bits,
                           __ATOMIC_SEQ_CST);
            return true;
        }
        default:
            *trap = VM_TRAP_R0000;
            return false;
        }
    }
    {
        Value stored;
        if (!vm_clone_value_head(vm, &vm->mod_ref->global_aggs, &val,
                                 &stored, trap)) {
            return false;
        }
        if (stored.type != g->type) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        if (pthread_mutex_lock(&vm->mod_ref->global_lock) != 0) {
            *trap = VM_TRAP_R0000;
            return false;
        }
        *cell = stored;
        cell->type = g->type;
        (void)pthread_mutex_unlock(&vm->mod_ref->global_lock);
    }
    return true;
}

static VmResult vm_exec(VmState *vmp, bool require_i32) {
#define vm (*vmp)
    VmResult result;
    TrapCode trap = VM_TRAP_NONE;
    size_t i;
    const BcModule *module = vmp->mod;
    memset(&result, 0, sizeof(result));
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
        vm.cur_pc = pc;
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
        case BC_PUSH_F32:
            if (ins.imm > UINT64_C(0xFFFFFFFF)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_f32(rt_f32_from_bits((uint32_t)ins.imm)),
                         &trap)) {
                goto finish;
            }
            break;
        case BC_PUSH_F64:
            if (!vm_push(&vm, make_f64(rt_f64_from_bits(ins.imm)), &trap)) {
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
            {
                const BcTypeDef *ltd =
                    vm_type(module, fn->local_types[ins.operand]);
                if (ltd != NULL && ltd->kind == (uint32_t)TY_ARRAY) {
                    Value copy;
                    if (!vm_clone_value(&vm, &fr->locals[ins.operand],
                                        &copy, &trap)) {
                        goto finish;
                    }
                    if (!vm_push(&vm, copy, &trap)) {
                        goto finish;
                    }
                } else if (!vm_push(&vm, fr->locals[ins.operand], &trap)) {
                    goto finish;
                }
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
        case BC_GLOBAL_LOAD:
            if (!vm_global_load(&vm, ins.operand, &val, &trap)) {
                goto finish;
            }
            if (!vm_push(&vm, val, &trap)) {
                goto finish;
            }
            break;
        case BC_GLOBAL_STORE:
            if (!vm_global_store(&vm, fr, ins.operand, &trap)) {
                goto finish;
            }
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
        case BC_NEG_F32:
            if (!vm_neg_float32(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_NEG_F64:
            if (!vm_neg_float64(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_NOT_BOOL:
            if (!vm_not_bool(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_BITNOT_I32:
            if (!vm_bitnot_i32(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_BITNOT_I64:
            if (!vm_bitnot_i64(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_BITNOT_U32:
            if (!vm_bitnot_u32(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_BITNOT_U64:
            if (!vm_bitnot_u64(&vm, fr, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_I32:
        case BC_SUB_I32:
        case BC_MUL_I32:
        case BC_DIV_I32:
        case BC_MOD_I32:
        case BC_AND_I32:
        case BC_OR_I32:
        case BC_XOR_I32:
        case BC_SHL_I32:
        case BC_SHR_I32:
            if (!vm_arith_signed32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_I64:
        case BC_SUB_I64:
        case BC_MUL_I64:
        case BC_DIV_I64:
        case BC_MOD_I64:
        case BC_AND_I64:
        case BC_OR_I64:
        case BC_XOR_I64:
        case BC_SHL_I64:
        case BC_SHR_I64:
            if (!vm_arith_signed64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_U32:
        case BC_SUB_U32:
        case BC_MUL_U32:
        case BC_DIV_U32:
        case BC_MOD_U32:
        case BC_AND_U32:
        case BC_OR_U32:
        case BC_XOR_U32:
        case BC_SHL_U32:
        case BC_SHR_U32:
            if (!vm_arith_unsigned32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_U64:
        case BC_SUB_U64:
        case BC_MUL_U64:
        case BC_DIV_U64:
        case BC_MOD_U64:
        case BC_AND_U64:
        case BC_OR_U64:
        case BC_XOR_U64:
        case BC_SHL_U64:
        case BC_SHR_U64:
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
        case BC_ADD_F32:
        case BC_SUB_F32:
        case BC_MUL_F32:
        case BC_DIV_F32:
            if (!vm_arith_float32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_ADD_F64:
        case BC_SUB_F64:
        case BC_MUL_F64:
        case BC_DIV_F64:
            if (!vm_arith_float64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_F32:
        case BC_NE_F32:
        case BC_LT_F32:
        case BC_LE_F32:
        case BC_GT_F32:
        case BC_GE_F32:
            if (!vm_cmp_float32(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_F64:
        case BC_NE_F64:
        case BC_LT_F64:
        case BC_LE_F64:
        case BC_GT_F64:
        case BC_GE_F64:
            if (!vm_cmp_float64(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_EQ_BOOL:
        case BC_NE_BOOL:
            if (!vm_cmp_bool(&vm, fr, op, &trap)) {
                goto finish;
            }
            break;
        case BC_LT_STR:
        case BC_LE_STR:
        case BC_GT_STR:
        case BC_GE_STR:
            if (!vm_cmp_str(&vm, fr, op, &trap)) {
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
            if (!vm_pop_typed(&vm, fr, TID_BOOL, &val, &trap)) {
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
            callee = &module->funcs[ins.operand];
            if ((callee->flags & BC_FUNC_EXTERN) != 0) {
                trap = VM_TRAP_R0005;
                goto finish;
            }
            if (vm.depth >= (size_t)VM_MAX_CALL_DEPTH) {
                trap = VM_TRAP_R0003;
                goto finish;
            }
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
                Value arg = vm.stack[vm.sp - (size_t)nparams + k];
                if (arg.type != callee->local_types[k]) {
                    free(locals);
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                locals[k] = arg;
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
        case BC_PUSH_FN: {
            const BcTypeDef *ftd;
            if (ins.operand >= module->nfuncs || ins.imm >= module->ntypes) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            ftd = vm_type(module, (TypeId)ins.imm);
            if (ftd == NULL || ftd->kind != (uint32_t)TY_FN_PTR) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_fn((TypeId)ins.imm, ins.operand), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_CALL_INDIRECT: {
            const BcTypeDef *ftd;
            const BcFunction *callee;
            uint32_t nargs;
            uint32_t fidx;
            size_t loc_count;
            Value *locals = NULL;
            size_t k;
            Frame *nf;
            if (ins.operand >= module->ntypes ||
                ins.imm > 255u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            ftd = vm_type(module, (TypeId)ins.operand);
            if (ftd == NULL || ftd->kind != (uint32_t)TY_FN_PTR ||
                ins.imm != (uint64_t)ftd->nfields ||
                (ftd->nfields > 0 && ftd->field_types == NULL)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            nargs = (uint32_t)ins.imm;
            if (vm.sp < fr->base ||
                (size_t)nargs + 1u > vm.sp - fr->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            {
                Value fval = vm.stack[vm.sp - (size_t)nargs - 1u];
                if (fval.type != (TypeId)ins.operand) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                fidx = fval.v.fn_idx;
            }
            if (fidx == UINT32_MAX) {
                trap = VM_TRAP_R0014;
                goto finish;
            }
            if (fidx >= module->nfuncs) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            callee = &module->funcs[fidx];
            if ((callee->flags & BC_FUNC_EXTERN) != 0) {
                trap = VM_TRAP_R0005;
                goto finish;
            }
            if (callee->nparams != nargs ||
                callee->nparams > callee->local_count) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (vm.depth >= (size_t)VM_MAX_CALL_DEPTH) {
                trap = VM_TRAP_R0003;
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
            for (k = 0; k < (size_t)nargs; k++) {
                Value arg = vm.stack[vm.sp - (size_t)nargs + k];
                if (arg.type != ftd->field_types[k] ||
                    arg.type != callee->local_types[k]) {
                    free(locals);
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                locals[k] = arg;
            }
            vm.sp -= (size_t)nargs + 1u;
            nf = &vm.frames[vm.depth];
            nf->func_idx = fidx;
            nf->pc = 0;
            nf->base = vm.sp;
            nf->locals = locals;
            nf->local_count = callee->local_count;
            vm.depth++;
            break;
        }
        case BC_CALL_BUILTIN:
            if (!vm_do_builtin(&vm, fr, ins.operand, ins.imm, &trap)) {
                goto finish;
            }
            break;
        case BC_STRUCT_NEW:
            if (!vm_struct_new(&vm, fr, ins.operand, &trap)) {
                goto finish;
            }
            break;
        case BC_ENUM_NEW:
            if (!vm_enum_new(&vm, fr, ins.operand, ins.imm, &trap)) {
                goto finish;
            }
            break;
        case BC_FIELD_GET: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint32_t fi = (uint32_t)ins.imm;
            if (td == NULL || td->kind != (uint32_t)TY_STRUCT ||
                ins.imm >= td->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, (TypeId)ins.operand, &val,
                              &trap)) {
                goto finish;
            }
            if (val.v.agg == NULL ||
                val.v.agg->type_id != (TypeId)ins.operand ||
                fi >= val.v.agg->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, val.v.agg->fields[fi], &trap)) {
                goto finish;
            }
            break;
        }
        case BC_FIELD_SET_LOCAL: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint32_t field = (uint32_t)(ins.imm >> 32);
            uint32_t slot = (uint32_t)(ins.imm & UINT32_MAX);
            Value fv;
            if (td == NULL || td->kind != (uint32_t)TY_STRUCT ||
                field >= td->nfields || slot >= fr->local_count ||
                fr->locals == NULL ||
                fr->locals[slot].type != (TypeId)ins.operand) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, td->field_types[field], &fv,
                              &trap)) {
                goto finish;
            }
            if (fr->locals[slot].v.agg == NULL ||
                fr->locals[slot].v.agg->type_id != (TypeId)ins.operand ||
                field >= fr->locals[slot].v.agg->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            fr->locals[slot].v.agg->fields[field] = fv;
            break;
        }
        case BC_FIELD_SET_REF: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint32_t field = (uint32_t)ins.imm;
            Value fv;
            Value rv;
            const BcTypeDef *rtd;
            if (td == NULL || td->kind != (uint32_t)TY_STRUCT ||
                field >= td->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, td->field_types[field], &fv,
                              &trap) ||
                !vm_pop_any(&vm, fr, &rv, &trap)) {
                goto finish;
            }
            rtd = vm_type(module, rv.type);
            if (rtd == NULL || rtd->kind != (uint32_t)TY_REF_MUT ||
                rtd->base != (TypeId)ins.operand || rv.v.ref == NULL ||
                rv.v.ref->type != (TypeId)ins.operand ||
                rv.v.ref->v.agg == NULL ||
                field >= rv.v.ref->v.agg->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            rv.v.ref->v.agg->fields[field] = fv;
            break;
        }
        case BC_FIELD_SET: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint32_t fi = (uint32_t)ins.imm;
            Value fv;
            Value bv;
            if (td == NULL || td->kind != (uint32_t)TY_STRUCT ||
                ins.imm >= td->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, td->field_types[fi], &fv, &trap) ||
                !vm_pop_typed(&vm, fr, (TypeId)ins.operand, &bv, &trap)) {
                goto finish;
            }
            if (bv.v.agg == NULL ||
                bv.v.agg->type_id != (TypeId)ins.operand ||
                fi >= bv.v.agg->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            bv.v.agg->fields[fi] = fv;
            break;
        }
        case BC_ENUM_TAG: {
            if (!vm_pop_typed(&vm, fr, (TypeId)ins.operand, &val,
                              &trap)) {
                goto finish;
            }
            if (val.v.agg == NULL ||
                val.v.agg->type_id != (TypeId)ins.operand) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_u32(val.v.agg->tag), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_ENUM_PAYLOAD: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint32_t variant = (uint32_t)(ins.imm & UINT32_MAX);
            uint32_t field = (uint32_t)(ins.imm >> 32);
            if (td == NULL || td->kind != (uint32_t)TY_ENUM ||
                variant >= td->nvariants ||
                field >= td->variants[variant].nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, (TypeId)ins.operand, &val,
                              &trap)) {
                goto finish;
            }
            if (val.v.agg == NULL ||
                val.v.agg->type_id != (TypeId)ins.operand ||
                val.v.agg->tag != variant ||
                field >= val.v.agg->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, val.v.agg->fields[field], &trap)) {
                goto finish;
            }
            break;
        }
        case BC_MAKE_REF: {
            TypeId local_ty;
            TypeId ref_ty;
            if (ins.operand >= fr->local_count || fr->locals == NULL ||
                ins.operand >= fn->local_count) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            local_ty = fn->local_types[ins.operand];
            ref_ty = bc_ref_type(module, local_ty, ins.imm != 0);
            if (ref_ty == TID_INVALID) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_ref(ref_ty, &fr->locals[ins.operand]),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_MAKE_GLOBAL_REF: {
            TypeId target_ty;
            TypeId ref_ty;
            const BcTypeDef *gtd;
            if (vmp->mod_ref == NULL || vmp->mod_ref->global_vals == NULL ||
                ins.operand >= module->nglobals || ins.imm > 1u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            target_ty = module->globals[ins.operand].type;
            gtd = vm_type(module, target_ty);
            if (gtd == NULL || gtd->kind == (uint32_t)TY_VOID ||
                gtd->kind == (uint32_t)TY_REF_SHARED ||
                gtd->kind == (uint32_t)TY_REF_MUT) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            ref_ty = bc_ref_type(module, target_ty, ins.imm != 0);
            if (ref_ty == TID_INVALID) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_ref(ref_ty,
                                       &vmp->mod_ref->global_vals[ins.operand]),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_DEREF_LOAD: {
            const BcTypeDef *td;
            if (!vm_pop_any(&vm, fr, &val, &trap)) {
                goto finish;
            }
            td = vm_type(module, val.type);
            if (td == NULL) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (td->kind == (uint32_t)TY_REF_SHARED ||
                td->kind == (uint32_t)TY_REF_MUT) {
                if (val.v.ref == NULL || val.v.ref->type != td->base) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                if (!vm_push(&vm, *val.v.ref, &trap)) {
                    goto finish;
                }
            } else if (td->kind == (uint32_t)TY_PTR ||
                       td->kind == (uint32_t)TY_PTR_MUT) {
                if (val.v.ptr.raw_base != NULL) {
                    int64_t rawv = 0;
                    Value *ap = vm_raw_check_access(&val, sizeof(int64_t),
                                                    false, &trap);
                    if (ap == NULL) {
                        goto finish;
                    }
                    if (td->base != TID_I64) {
                        trap = VM_TRAP_R0000;
                        goto finish;
                    }
                    memcpy(&rawv, ap, sizeof(rawv));
                    if (!vm_push(&vm, make_i64(rawv), &trap)) {
                        goto finish;
                    }
                } else if (val.v.ptr.base == NULL) {
                    trap = VM_TRAP_R0014;
                    goto finish;
                } else if (!vm_push(&vm, val.v.ptr.base[val.v.ptr.index],
                                    &trap)) {
                    goto finish;
                }
            } else {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            break;
        }
        case BC_DEREF_STORE: {
            Value rv;
            const BcTypeDef *td;
            if (!vm_pop_any(&vm, fr, &val, &trap) ||
                !vm_pop_any(&vm, fr, &rv, &trap)) {
                goto finish;
            }
            td = vm_type(module, rv.type);
            if (td == NULL || val.type != td->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (td->kind == (uint32_t)TY_REF_MUT) {
                if (rv.v.ref == NULL || rv.v.ref->type != td->base) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                *rv.v.ref = val;
            } else if (td->kind == (uint32_t)TY_PTR_MUT) {
                if (rv.v.ptr.raw_base != NULL) {
                    Value *ap = vm_raw_check_access(&rv, sizeof(int64_t),
                                                    false, &trap);
                    if (ap == NULL) {
                        goto finish;
                    }
                    if (td->base != TID_I64 || val.type != TID_I64) {
                        trap = VM_TRAP_R0000;
                        goto finish;
                    }
                    memcpy(ap, &val.v.i64, sizeof(val.v.i64));
                } else if (rv.v.ptr.base == NULL) {
                    trap = VM_TRAP_R0014;
                    goto finish;
                } else {
                    rv.v.ptr.base[rv.v.ptr.index] = val;
                }
            } else {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            break;
        }
        case BC_CAST:
            if (!vm_cast(&vm, fr, (TypeId)ins.operand, &trap)) {
                goto finish;
            }
            break;
        case BC_SPAWN:
            if (!vm_do_spawn(&vm, fr, &ins, &trap)) {
                goto finish;
            }
            break;
        case BC_SCOPE_ENTER:
            rt_scope_enter();
            break;
        case BC_SCOPE_EXIT:
            rt_scope_exit();
            break;
        case BC_SCOPE_TRACK: {
            Value *tv;
            if (vm.sp <= fr->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            tv = &vm.stack[vm.sp - 1u];
            if (tv->type != TID_THREAD || tv->v.thread == NULL) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            rt_scope_track(tv->v.thread);
            break;
        }
        case BC_SELECT_BEGIN:
            rt_select_begin();
            break;
        case BC_SELECT_ARM: {
            Value a;
            Value b;
            if (ins.operand == 0u) {
                const BcTypeDef *rtd;
                if (!vm_pop_any(&vm, fr, &a, &trap) ||
                    !vm_pop_any(&vm, fr, &b, &trap)) {
                    goto finish;
                }
                rtd = vm_type(module, a.type);
                if (rtd == NULL ||
                    rtd->kind != (uint32_t)TY_REF_MUT ||
                    a.v.ref == NULL || a.v.ref->type != rtd->base ||
                    b.v.chan == NULL ||
                    vm_kind(module, b.type) != TY_CHAN) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                rt_select_add_recv(b.v.chan, a.v.ref);
            } else if (ins.operand == 1u) {
                if (!vm_pop_any(&vm, fr, &a, &trap) ||
                    !vm_pop_any(&vm, fr, &b, &trap)) {
                    goto finish;
                }
                if (b.v.chan == NULL ||
                    vm_kind(module, b.type) != TY_CHAN) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                if (!vm_payload_prepare(&vm, &a)) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                rt_select_add_send(b.v.chan, &a);
            } else if (ins.operand == 2u) {
                if (!vm_pop_any(&vm, fr, &a, &trap)) {
                    goto finish;
                }
                if (a.v.chan == NULL ||
                    vm_kind(module, a.type) != TY_CHAN) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                rt_select_add_closed(a.v.chan);
            } else if (ins.operand == 3u) {
                rt_select_add_default();
            } else {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            break;
        }
        case BC_SELECT_RUN: {
            int64_t idx = rt_select_run();
            if (!vm_push(&vm, make_i64(idx), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_MAKE_CLOSURE: {
            uint32_t target = ins.operand;
            TypeId ft = BC_CLOSURE_IMM_TYPE(ins.imm);
            uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins.imm);
            const BcFunction *callee;
            const BcTypeDef *ftd;
            VmClosure *cl;
            uint32_t k;
            if (target >= module->nfuncs || ft >= module->ntypes ||
                (size_t)target >= (size_t)module->nfuncs) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            callee = &module->funcs[target];
            ftd = vm_type(module, ft);
            if ((callee->flags & BC_FUNC_EXTERN) != 0 || ftd == NULL ||
                ftd->kind != (uint32_t)TY_FN ||
                ncap > AEGIR_MAX_PARAMS ||
                ftd->nfields + ncap != callee->nparams ||
                callee->ret_type != ftd->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            cl = (VmClosure *)rt_box_alloc(sizeof(VmClosure));
            cl->func_idx = target;
            cl->nenv = ncap;
            if (ncap > 0) {
                cl->env = (Value *)rt_box_alloc((size_t)ncap * sizeof(Value));
                for (k = ncap; k > 0; k--) {
                    Value cv;
                    if (!vm_pop_any(&vm, fr, &cv, &trap)) {
                        goto finish;
                    }
                    if (cv.type != callee->local_types[ftd->nfields + k - 1u]) {
                        trap = VM_TRAP_R0000;
                        goto finish;
                    }
                    cl->env[k - 1u] = cv;
                }
            }
            if (!vm_push(&vm, make_closure(ft, cl), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_CALL_FN: {
            TypeId ft = (TypeId)ins.operand;
            const BcTypeDef *ftd = vm_type(module, ft);
            Value fv;
            VmClosure *cl;
            const BcFunction *callee;
            uint32_t nargs;
            uint32_t k;
            size_t loc_count;
            Value *locals = NULL;
            Frame *nf;
            if (ftd == NULL || ftd->kind != (uint32_t)TY_FN ||
                ins.imm != 0 ||
                !vm_pop_typed(&vm, fr, ft, &fv, &trap)) {
                if (trap == VM_TRAP_NONE) {
                    trap = VM_TRAP_R0000;
                }
                goto finish;
            }
            cl = fv.v.fn;
            if (cl == NULL || cl->func_idx >= module->nfuncs) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            callee = &module->funcs[cl->func_idx];
            nargs = ftd->nfields;
            if ((callee->flags & BC_FUNC_EXTERN) != 0 ||
                callee->nparams != nargs + cl->nenv ||
                callee->ret_type != ftd->base ||
                vm.sp < fr->base ||
                (size_t)nargs > vm.sp - fr->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (vm.depth >= (size_t)VM_MAX_CALL_DEPTH) {
                trap = VM_TRAP_R0003;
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
            for (k = 0; k < nargs; k++) {
                Value arg = vm.stack[vm.sp - (size_t)nargs + k];
                if (arg.type != ftd->field_types[k]) {
                    free(locals);
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                locals[k] = arg;
            }
            for (k = 0; k < cl->nenv; k++) {
                Value ev = cl->env[k];
                if (ev.type != callee->local_types[nargs + k]) {
                    free(locals);
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                locals[nargs + k] = ev;
            }
            vm.sp -= (size_t)nargs;
            nf = &vm.frames[vm.depth];
            nf->func_idx = cl->func_idx;
            nf->pc = 0;
            nf->base = vm.sp;
            nf->locals = locals;
            nf->local_count = callee->local_count;
            vm.depth++;
            break;
        }
        case BC_RETURN_VALUE:
        case BC_RETURN_VOID: {
            bool has_value = (op == BC_RETURN_VALUE);
            Value rv;
            Value *locals;
            memset(&rv, 0, sizeof(rv));
            if (has_value) {
                if (vm_kind(module, fn->ret_type) == TY_VOID ||
                    !vm_pop_typed(&vm, fr, fn->ret_type, &rv, &trap)) {
                    if (trap == VM_TRAP_NONE) {
                        trap = VM_TRAP_R0000;
                    }
                    goto finish;
                }
            } else if (vm_kind(module, fn->ret_type) != TY_VOID) {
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
                if (rt_exc_pending()) {
                    if (vm.thread_entry) {
                        result.trapped = false;
                        result.trap = VM_TRAP_NONE;
                        result.exit_value = 0;
                        goto finish;
                    }
                    trap = VM_TRAP_R0015;
                    goto finish;
                }
                if (require_i32 &&
                    (!has_value || rv.type != TID_I32)) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                result.trapped = false;
                result.exit_value =
                    (has_value && rv.type == TID_I32) ? rv.v.i32 : 0;
                goto finish;
            }
            if (has_value) {
                if (!vm_push(&vm, rv, &trap)) {
                    goto finish;
                }
            }
            break;
        }
        case BC_EQ_STR:
        case BC_NE_STR: {
            Value rv;
            Value lv;
            bool eq;
            if (!vm_pop_typed(&vm, fr, TID_STR, &rv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_STR, &lv, &trap)) {
                goto finish;
            }
            eq = rt_str_eq(lv.v.str.data, lv.v.str.len,
                           rv.v.str.data, rv.v.str.len);
            if (op == BC_NE_STR) {
                eq = !eq;
            }
            if (!vm_push(&vm, make_bool(eq), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_ARRAY_NEW: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            Agg *agg;
            uint32_t ai;
            if (td == NULL || td->kind != (uint32_t)TY_ARRAY ||
                ins.imm != td->array_len) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            agg = vm_alloc_agg(&vm, (TypeId)ins.operand, td->array_len,
                               &trap);
            if (agg == NULL) {
                goto finish;
            }
            for (ai = td->array_len; ai > 0; ai--) {
                Value item;
                if (!vm_pop_typed(&vm, fr, td->base, &item, &trap)) {
                    goto finish;
                }
                agg->fields[ai - 1u] = item;
            }
            if (!vm_push(&vm, make_agg((TypeId)ins.operand, agg), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_ARRAY_GET:
        case BC_ARRAY_GET_NC: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            Value idxv;
            Value arr;
            if (td == NULL || td->kind != (uint32_t)TY_ARRAY) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, (TypeId)ins.operand, &arr, &trap)) {
                goto finish;
            }
            if (arr.v.agg == NULL || idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= (uint64_t)td->array_len ||
                (uint64_t)idxv.v.i64 >= (uint64_t)arr.v.agg->nfields) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            if (!vm_push(&vm, arr.v.agg->fields[(size_t)idxv.v.i64],
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_STR_FROM: {
            TypeId src = (TypeId)ins.operand;
            Value v;
            const uint8_t *p = NULL;
            uint32_t n = 0;
            if (!vm_pop_typed(&vm, fr, src, &v, &trap)) {
                goto finish;
            }
            if (src == TID_STR) {
                rt_str_fmt_str(v.v.str.data, v.v.str.len, ins.imm, &p, &n);
            } else if (src == TID_BOOL) {
                rt_str_fmt_bool(v.v.b, ins.imm, &p, &n);
            } else if (src == TID_I32) {
                rt_str_fmt_i32(v.v.i32, ins.imm, &p, &n);
            } else if (src == TID_I64) {
                rt_str_fmt_i64(v.v.i64, ins.imm, &p, &n);
            } else if (src == TID_U32) {
                rt_str_fmt_u32(v.v.u32, ins.imm, &p, &n);
            } else if (src == TID_U64) {
                rt_str_fmt_u64(v.v.u64, ins.imm, &p, &n);
            } else if (src == TID_F32) {
                rt_str_fmt_f32(v.v.f32, ins.imm, &p, &n);
            } else if (src == TID_F64) {
                rt_str_fmt_f64(v.v.f64, ins.imm, &p, &n);
            } else {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_str(p, n), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_STR_GET: {
            Value idxv;
            Value sv;
            if (!vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_STR, &sv, &trap)) {
                goto finish;
            }
            if (sv.v.str.data == NULL || idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >=
                    (uint64_t)(sv.v.str.len & RT_STR_LEN_MASK)) {
                trap = VM_TRAP_R0011;
                goto finish;
            }
            if (!vm_push(&vm, make_i32(
                    (int32_t)sv.v.str.data[(size_t)idxv.v.i64]), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_ARRAY_SET_LOCAL:
        case BC_ARRAY_SET_LOCAL_NC: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint64_t slot = ins.imm;
            Value idxv;
            Value aval;
            if (td == NULL || td->kind != (uint32_t)TY_ARRAY ||
                slot >= fr->local_count || fr->locals == NULL ||
                slot >= fn->local_count ||
                fn->local_types[slot] != (TypeId)ins.operand) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, td->base, &aval, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap)) {
                goto finish;
            }
            if (fr->locals[slot].v.agg == NULL || idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= (uint64_t)td->array_len ||
                fr->locals[slot].v.agg->type_id != (TypeId)ins.operand) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            fr->locals[slot].v.agg->fields[(size_t)idxv.v.i64] = aval;
            break;
        }
        case BC_SLOT_LOAD: {
            Value idxv;
            Value bv;
            VmBuf *b;
            TypeId t = (TypeId)ins.operand;
            if (t >= module->ntypes || module->types[t].kind == 0u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_BUF, &bv, &trap)) {
                goto finish;
            }
            b = bv.v.vbuf;
            if (b == NULL || idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= (uint64_t)b->cap ||
                b->items == NULL) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            if (b->items[(size_t)idxv.v.i64].type != t) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, b->items[(size_t)idxv.v.i64], &trap)) {
                goto finish;
            }
            break;
        }
        case BC_BOX_FREE: {
            Value bv;
            if (!vm_pop_typed(&vm, fr, (TypeId)ins.operand, &bv, &trap)) {
                goto finish;
            }
            break;
        }
        case BC_BOX_NONNULL: {
            Value bv;
            Value out;
            if (!vm_pop_typed(&vm, fr, (TypeId)ins.operand, &bv, &trap)) {
                goto finish;
            }
            memset(&out, 0, sizeof(out));
            out.type = TID_BOOL;
            out.v.b = bv.v.agg != NULL;
            if (!vm_push(&vm, out, &trap)) {
                goto finish;
            }
            break;
        }
        case BC_STR_RETAIN: {
            Value sv;
            if (!vm_pop_typed(&vm, fr, TID_STR, &sv, &trap)) {
                goto finish;
            }
            rt_str_retain_fast(sv.v.str.data, sv.v.str.len);
            if (!vm_push(&vm, sv, &trap)) {
                goto finish;
            }
            break;
        }
        case BC_STR_RELEASE: {
            Value sv;
            if (!vm_pop_typed(&vm, fr, TID_STR, &sv, &trap)) {
                goto finish;
            }
            rt_str_release_fast(sv.v.str.data, sv.v.str.len);
            break;
        }
        case BC_SLOT_RESERVE: {
            Value capv;
            Value bv;
            if (!vm_pop_typed(&vm, fr, TID_I64, &capv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_BUF, &bv, &trap) ||
                !vm_buf_reserve(bv.v.vbuf, capv.v.i64, &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLOT_REF: {
            Value idxv;
            Value bv;
            VmBuf *b;
            TypeId t = (TypeId)ins.operand;
            TypeId ref_ty = bc_ref_type(module, t, ins.imm != 0);
            if (!vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_BUF, &bv, &trap)) {
                goto finish;
            }
            b = bv.v.vbuf;
            if (b == NULL || idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= (uint64_t)b->cap) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            if (ref_ty == TID_INVALID ||
                b->items[(size_t)idxv.v.i64].type != t) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_ref(ref_ty, &b->items[(size_t)idxv.v.i64]),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_FIELD_REF: {
            const BcTypeDef *td = vm_type(module, (TypeId)ins.operand);
            uint32_t field = (uint32_t)(ins.imm >> 32);
            const BcTypeDef *rtd;
            TypeId ref_ty;
            Value rv;
            if (td == NULL || td->kind != (uint32_t)TY_STRUCT ||
                field >= td->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            ref_ty = bc_ref_type(module, td->field_types[field],
                                      (ins.imm & 1u) != 0);
            if (!vm_pop_any(&vm, fr, &rv, &trap)) {
                goto finish;
            }
            rtd = vm_type(module, rv.type);
            if (ref_ty == TID_INVALID || rtd == NULL ||
                (rtd->kind != (uint32_t)TY_REF_MUT &&
                 rtd->kind != (uint32_t)TY_REF_SHARED) ||
                rtd->base != (TypeId)ins.operand || rv.v.ref == NULL ||
                rv.v.ref->type != (TypeId)ins.operand ||
                rv.v.ref->v.agg == NULL ||
                field >= rv.v.ref->v.agg->nfields) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_ref(ref_ty,
                                       &rv.v.ref->v.agg->fields[field]),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLOT_STORE: {
            Value sval;
            Value idxv;
            Value bv;
            VmBuf *b;
            TypeId t = (TypeId)ins.operand;
            if (!vm_pop_typed(&vm, fr, t, &sval, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_BUF, &bv, &trap)) {
                goto finish;
            }
            b = bv.v.vbuf;
            if (b == NULL || idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= (uint64_t)b->cap ||
                b->items == NULL) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            b->items[(size_t)idxv.v.i64] = sval;
            break;
        }
        case BC_SLOT_TRY_PUSH: {
            Value sval;
            Value capv;
            Value idxv;
            Value bv;
            VmBuf *b;
            int64_t push_result = -1;
            TypeId t = (TypeId)ins.operand;
            if (t >= module->ntypes) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, t, &sval, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &capv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_BUF, &bv, &trap)) {
                goto finish;
            }
            b = bv.v.vbuf;
            if (b != NULL && b->items != NULL && capv.v.i64 > 0 &&
                idxv.v.i64 >= 0 &&
                (uint64_t)idxv.v.i64 < (uint64_t)capv.v.i64 &&
                (uint64_t)idxv.v.i64 < (uint64_t)b->cap) {
                b->items[(size_t)idxv.v.i64] = sval;
                push_result = idxv.v.i64 + 1;
            }
            if (!vm_push(&vm, make_i64(push_result), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLOT_GET_OPT: {
            Value lenv;
            Value idxv;
            Value bv;
            VmBuf *b;
            Agg *agg;
            TypeId t = (TypeId)ins.operand;
            TypeId opt = (TypeId)ins.imm;
            bool some = false;
            if (t >= module->ntypes || opt >= module->ntypes) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, TID_I64, &lenv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_BUF, &bv, &trap)) {
                goto finish;
            }
            b = bv.v.vbuf;
            if (b != NULL && b->items != NULL &&
                idxv.v.i64 >= 0 && lenv.v.i64 > 0 &&
                (uint64_t)idxv.v.i64 < (uint64_t)lenv.v.i64 &&
                (uint64_t)idxv.v.i64 < (uint64_t)b->cap) {
                if (b->items[(size_t)idxv.v.i64].type != t) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                some = true;
            }
            agg = vm_alloc_agg(&vm, opt, some ? 1u : 0u, &trap);
            if (agg == NULL) {
                goto finish;
            }
            agg->tag = some ? 1u : 0u;
            if (some) {
                agg->fields[0] = b->items[(size_t)idxv.v.i64];
            }
            if (!vm_push(&vm, make_agg(opt, agg), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_MAKE_SLICE: {
            const BcTypeDef *std = vm_type(module, (TypeId)ins.operand);
            const BcTypeDef *atd;
            TypeId at;
            Value av;
            if (std == NULL ||
                (std->kind != (uint32_t)TY_SLICE_SHARED &&
                 std->kind != (uint32_t)TY_SLICE_MUT) ||
                ins.imm >= fr->local_count ||
                ins.imm >= fn->local_count || fr->locals == NULL) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            at = fn->local_types[ins.imm];
            atd = vm_type(module, at);
            if (atd == NULL || atd->kind != (uint32_t)TY_ARRAY ||
                atd->base != std->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            av = fr->locals[ins.imm];
            if (av.type != at || av.v.agg == NULL ||
                av.v.agg->type_id != at ||
                av.v.agg->nfields != atd->array_len) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_slice((TypeId)ins.operand,
                                         av.v.agg->fields,
                                         (uint64_t)atd->array_len),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLICE_NEW: {
            const BcTypeDef *std = vm_type(module, (TypeId)ins.operand);
            uint32_t count = (uint32_t)ins.imm;
            Value *items;
            uint32_t ai;
            if (std == NULL ||
                (std->kind != (uint32_t)TY_SLICE_SHARED &&
                 std->kind != (uint32_t)TY_SLICE_MUT) ||
                count > AEGIR_MAX_ARRAY_LEN) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            items = vm_alloc_slice_items(&vm, (uint64_t)count, &trap);
            if (count > 0 && items == NULL) {
                goto finish;
            }
            for (ai = count; ai > 0; ai--) {
                Value ev;
                if (!vm_pop_typed(&vm, fr, std->base, &ev, &trap)) {
                    goto finish;
                }
                items[ai - 1u] = ev;
            }
            if (!vm_push(&vm, make_slice((TypeId)ins.operand, items,
                                         (uint64_t)count),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLICE_RANGE: {
            Value hiv;
            Value lov;
            Value slv;
            const BcTypeDef *std;
            uint64_t lo;
            uint64_t hi;
            Value *items;
            if (!vm_pop_typed(&vm, fr, TID_I64, &hiv, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &lov, &trap) ||
                !vm_pop_any(&vm, fr, &slv, &trap)) {
                goto finish;
            }
            std = vm_type(module, slv.type);
            if (std == NULL ||
                (std->kind != (uint32_t)TY_SLICE_SHARED &&
                 std->kind != (uint32_t)TY_SLICE_MUT)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (lov.v.i64 < 0 || hiv.v.i64 < lov.v.i64 ||
                (uint64_t)hiv.v.i64 > slv.v.slice.len) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            lo = (uint64_t)lov.v.i64;
            hi = (uint64_t)hiv.v.i64;
            items = (slv.v.slice.items == NULL)
                        ? NULL
                        : slv.v.slice.items + (size_t)lo;
            if (!vm_push(&vm, make_slice(slv.type, items, hi - lo), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLICE_GET: {
            Value idxv;
            Value slv;
            const BcTypeDef *std;
            if (!vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_any(&vm, fr, &slv, &trap)) {
                goto finish;
            }
            std = vm_type(module, slv.type);
            if (std == NULL ||
                (std->kind != (uint32_t)TY_SLICE_SHARED &&
                 std->kind != (uint32_t)TY_SLICE_MUT)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= slv.v.slice.len ||
                slv.v.slice.items == NULL) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            if (!vm_push(&vm,
                         slv.v.slice.items[(size_t)idxv.v.i64], &trap)) {
                goto finish;
            }
            break;
        }
        case BC_SLICE_SET: {
            Value slv;
            Value idxv;
            const BcTypeDef *std;
            if (!vm_pop_any(&vm, fr, &val, &trap) ||
                !vm_pop_typed(&vm, fr, TID_I64, &idxv, &trap) ||
                !vm_pop_any(&vm, fr, &slv, &trap)) {
                goto finish;
            }
            std = vm_type(module, slv.type);
            if (std == NULL || std->kind != (uint32_t)TY_SLICE_MUT ||
                val.type != std->base) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (idxv.v.i64 < 0 ||
                (uint64_t)idxv.v.i64 >= slv.v.slice.len ||
                slv.v.slice.items == NULL) {
                trap = VM_TRAP_R0010;
                goto finish;
            }
            slv.v.slice.items[(size_t)idxv.v.i64] = val;
            break;
        }
        case BC_SLICE_LEN: {
            Value slv;
            const BcTypeDef *std;
            if (!vm_pop_any(&vm, fr, &slv, &trap)) {
                goto finish;
            }
            std = vm_type(module, slv.type);
            if (std == NULL ||
                (std->kind != (uint32_t)TY_SLICE_SHARED &&
                 std->kind != (uint32_t)TY_SLICE_MUT)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_i64((int64_t)slv.v.slice.len), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_PTR_NULL: {
            const BcTypeDef *ptd = vm_type(module, (TypeId)ins.operand);
            if (ptd == NULL ||
                (ptd->kind != (uint32_t)TY_PTR &&
                 ptd->kind != (uint32_t)TY_PTR_MUT)) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_push(&vm, make_ptr((TypeId)ins.operand, NULL, 0),
                         &trap)) {
                goto finish;
            }
            break;
        }
        case BC_PTR_ADD:
        case BC_PTR_SUB: {
            Value nv;
            Value pv;
            const BcTypeDef *ptd;
            int64_t delta;
            int64_t new_index;
            if (!vm_pop_typed(&vm, fr, TID_I64, &nv, &trap) ||
                !vm_pop_any(&vm, fr, &pv, &trap)) {
                goto finish;
            }
            ptd = vm_type(module, pv.type);
            if (ptd == NULL ||
                (ptd->kind != (uint32_t)TY_PTR &&
                 ptd->kind != (uint32_t)TY_PTR_MUT) ||
                pv.type != (TypeId)ins.operand) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (pv.v.ptr.base == NULL && pv.v.ptr.raw_base == NULL) {
                trap = VM_TRAP_R0014;
                goto finish;
            }
            delta = (op == BC_PTR_ADD) ? nv.v.i64
                      : (nv.v.i64 == INT64_MIN ? INT64_MAX : -nv.v.i64);
            if (op == BC_PTR_SUB && nv.v.i64 == INT64_MIN) {
                trap = VM_TRAP_R0002;
                goto finish;
            }
            if (__builtin_add_overflow(pv.v.ptr.index, delta,
                                       &new_index)) {
                trap = VM_TRAP_R0002;
                goto finish;
            }
            if (pv.v.ptr.raw_base != NULL) {
                if (!vm_push(&vm, make_raw_ptr(pv.type, pv.v.ptr.raw_base,
                                               new_index), &trap)) {
                    goto finish;
                }
            } else if (!vm_push(&vm, make_ptr(pv.type, pv.v.ptr.base,
                                              new_index), &trap)) {
                goto finish;
            }
            break;
        }
        case BC_CONTRACT_CHECK: {
            if (ins.operand > (uint32_t)CONTRACT_DECREASES ||
                ins.imm != 0u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, TID_BOOL, &val, &trap)) {
                goto finish;
            }
            if (!val.v.b) {
                switch ((ContractKind)ins.operand) {
                case CONTRACT_REQUIRES:
                    trap = VM_TRAP_R0006;
                    break;
                case CONTRACT_ENSURES:
                    trap = VM_TRAP_R0007;
                    break;
                case CONTRACT_INVARIANT:
                    trap = VM_TRAP_R0008;
                    break;
                case CONTRACT_DECREASES:
                    trap = VM_TRAP_R0009;
                    break;
                }
                goto finish;
            }
            break;
        }
        case BC_TRAP_INTERNAL:
            trap = VM_TRAP_R0000;
            goto finish;
        case BC_THROW: {
            TypeId et = (TypeId)ins.operand;
            Agg *agg;
            if (et >= module->ntypes || ins.imm != 0 ||
                vm_kind(module, et) != TY_ENUM || rt_exc_pending()) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (!vm_pop_typed(&vm, fr, et, &val, &trap)) {
                goto finish;
            }
            agg = val.v.agg;
            if (agg == NULL || agg->tag > 1u || agg->nfields < 1u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (agg->tag == 0u) {
                if (agg->fields[0].type != TID_STR) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                rt_exc_throw_str(0u, agg->fields[0].v.str.data,
                                 agg->fields[0].v.str.len);
            } else {
                if (agg->fields[0].type != TID_I64) {
                    trap = VM_TRAP_R0000;
                    goto finish;
                }
                rt_exc_throw_i64(1u, agg->fields[0].v.i64);
            }
            vm_exc_capture(&vm);
            break;
        }
        case BC_EXC_CHECK:
            if (ins.imm != 0 || ins.operand >= fn->code_len) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            if (rt_exc_pending()) {
                vm.sp = fr->base;
                fr->pc = ins.operand;
            }
            break;
        case BC_EXC_TAKE: {
            uint32_t slot = ins.operand;
            TypeId et = (TypeId)ins.imm;
            RtException ex;
            Agg *agg;
            Value ev;
            if (slot >= fr->local_count || fr->locals == NULL ||
                et >= module->ntypes || vm_kind(module, et) != TY_ENUM ||
                fr->locals[slot].type != et || !rt_exc_pending()) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            ex = rt_exc_take();
            if (ex.tag > 1u) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            agg = vm_alloc_agg(&vm, et, 1u, &trap);
            if (agg == NULL) {
                goto finish;
            }
            agg->tag = ex.tag;
            if (ex.tag == 0u) {
                agg->fields[0] = make_str(ex.str, ex.str_len);
            } else {
                agg->fields[0] = make_i64(ex.i64);
            }
            ev = make_agg(et, agg);
            fr->locals[slot] = ev;
            break;
        }
        case BC_ZERO: {
            TypeId zt = (TypeId)ins.operand;
            Value z;
            if (zt >= module->ntypes || ins.imm != 0 ||
                vm_kind(module, zt) == TY_VOID) {
                trap = VM_TRAP_R0000;
                goto finish;
            }
            memset(&z, 0, sizeof(z));
            z.type = zt;
            if (!vm_push(&vm, z, &trap)) {
                goto finish;
            }
            break;
        }
        case BC_OP_COUNT:
        default:
            trap = VM_TRAP_R0000;
            goto finish;
        }
    }

finish:
    if (trap != VM_TRAP_NONE) {
        RtTrapFrame rf[RT_REPORT_MAX_FRAMES];
        size_t total = vm.depth;
        size_t nf = 0;
        if (trap == VM_TRAP_R0015) {
            uint32_t n = rt_exc_nframes;
            if (n > RT_REPORT_MAX_FRAMES) {
                n = RT_REPORT_MAX_FRAMES;
            }
            for (i = 0; i < n; i++) {
                rf[i].file = rt_exc_frames[i].file;
                rf[i].func = rt_exc_frames[i].func;
                rf[i].func_len = rt_exc_frames[i].func_len;
                rf[i].line = rt_exc_frames[i].line;
                rf[i].col = rt_exc_frames[i].col;
            }
            rt_emit_trap_report(vm_rt_trap(trap), NULL, rf, n,
                                (size_t)rt_exc_total_frames);
        } else {
            for (i = 0; i < total && nf < RT_REPORT_MAX_FRAMES; i++) {
                size_t fi = total - 1u - i;
                Frame *f = &vm.frames[fi];
                const BcFunction *bfn = NULL;
                uint32_t show_pc = 0;
                if (f->func_idx < module->nfuncs) {
                    bfn = &module->funcs[f->func_idx];
                }
                if (fi == total - 1u) {
                    show_pc = vm.cur_pc;
                } else if (f->pc > 0u) {
                    show_pc = f->pc - 1u;
                }
                rf[nf].file = vm.source_path;
                rf[nf].func = bfn != NULL ? (const char *)bfn->name : NULL;
                rf[nf].func_len = bfn != NULL ? bfn->name_len : 0u;
                rf[nf].line = 0u;
                rf[nf].col = 0u;
                if (bfn != NULL && show_pc < bfn->code_len) {
                    rf[nf].line = bfn->code[show_pc].line;
                    rf[nf].col = bfn->code[show_pc].col;
                }
                nf++;
            }
            rt_emit_trap_report(vm_rt_trap(trap), NULL, rf, nf, total);
        }
    }
    if (trap != VM_TRAP_NONE) {
        result.trapped = true;
        result.trap = trap;
        result.exit_value = 0;
        return result;
    }
    result.trapped = false;
    result.trap = VM_TRAP_NONE;
    return result;
#undef vm
}
typedef struct VmStrSeen {
    const uint8_t **items;
    size_t len;
    size_t cap;
} VmStrSeen;

static void vm_release_owned_str_once(const Value *v, VmStrSeen *seen) {
    size_t k;
    const uint8_t *p;
    if (v == NULL || v->type != TID_STR) {
        return;
    }
    if ((v->v.str.len & RT_STR_OWNED_BIT) == 0u || v->v.str.data == NULL) {
        return;
    }
    p = v->v.str.data;
    for (k = 0; k < seen->len; k++) {
        if (seen->items[k] == p) {
            return;
        }
    }
    if (seen->len == seen->cap) {
        size_t ncap = seen->cap == 0 ? 16u : seen->cap * 2u;
        const uint8_t **fresh = (const uint8_t **)realloc(
            seen->items, ncap * sizeof(const uint8_t *));
        if (fresh == NULL) {
            return;
        }
        seen->items = fresh;
        seen->cap = ncap;
    }
    seen->items[seen->len++] = p;
    rt_str_free_slow(p);
}

static void vm_free_owned_strs_on_trap(VmState *vm) {
    VmStrSeen seen = {NULL, 0, 0};
    size_t i;
    size_t j;
    if (vm == NULL) {
        return;
    }
    if (vm->frames != NULL) {
        for (i = 0; i < vm->depth; i++) {
            const Frame *f = &vm->frames[i];
            if (f->locals != NULL) {
                for (j = 0; j < f->local_count; j++) {
                    vm_release_owned_str_once(&f->locals[j], &seen);
                }
            }
        }
    }
    if (vm->stack != NULL) {
        for (i = 0; i < vm->sp; i++) {
            vm_release_owned_str_once(&vm->stack[i], &seen);
        }
    }
    free(seen.items);
}

static void vm_cleanup(VmState *vm) {
    size_t i;
    if (vm == NULL) {
        return;
    }
    if (vm->frames != NULL) {
        for (i = 0; i < vm->depth; i++) {
            free(vm->frames[i].locals);
        }
        free(vm->frames);
        vm->frames = NULL;
    }
    free(vm->stack);
    vm->stack = NULL;
    free(vm->tls_vals);
    vm->tls_vals = NULL;
    while (vm->aggs != NULL) {
        Agg *next = vm->aggs->next;
        free(vm->aggs);
        vm->aggs = next;
    }
    while (vm->bufs != NULL) {
        VmBuf *next = vm->bufs->next;
        free(vm->bufs->items);
        free(vm->bufs);
        vm->bufs = next;
    }
    while (vm->slices != NULL) {
        VmSliceBuf *next = vm->slices->next;
        free(vm->slices->items);
        free(vm->slices);
        vm->slices = next;
    }
    vm->depth = 0;
    vm->sp = 0;
}

static VmResult vm_run_phase(VmState *vm, uint32_t func_idx,
                             bool require_i32) {
    const BcFunction *fn;
    Value *locals = NULL;
    VmResult result;
    size_t i;
    memset(&result, 0, sizeof(result));
    if (vm->mod == NULL || func_idx >= vm->mod->nfuncs ||
        vm->frames == NULL || vm->stack == NULL) {
        rt_emit_trap_report(vm_rt_trap(VM_TRAP_R0000), NULL, NULL, 0, 0);
        result.trapped = true;
        result.trap = VM_TRAP_R0000;
        return result;
    }
    fn = &vm->mod->funcs[func_idx];
    if (fn->local_count > 0) {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)fn->local_count, sizeof(Value),
                              &bytes)) {
            rt_emit_trap_report(vm_rt_trap(VM_TRAP_R0000), NULL, NULL, 0, 0);
            result.trapped = true;
            result.trap = VM_TRAP_R0000;
            return result;
        }
        locals = (Value *)calloc(1, bytes);
        if (locals == NULL) {
            rt_emit_trap_report(vm_rt_trap(VM_TRAP_R0000), NULL, NULL, 0, 0);
            result.trapped = true;
            result.trap = VM_TRAP_R0000;
            return result;
        }
        for (i = 0; i < (size_t)fn->local_count; i++) {
            locals[i].type = fn->local_types[i];
        }
    }
    memset(&vm->frames[0], 0, sizeof(vm->frames[0]));
    vm->frames[0].func_idx = func_idx;
    vm->frames[0].pc = 0;
    vm->frames[0].base = 0;
    vm->frames[0].locals = locals;
    vm->frames[0].local_count = fn->local_count;
    vm->depth = 1;
    vm->sp = 0;
    vm->cur_pc = 0;
    return vm_exec(vm, require_i32);
}

VmResult vm_run(const BcModule *module) {
    return vm_run_ex(module, NULL);
}

VmResult vm_run_ex(const BcModule *module, const char *source_path) {
    VmState vm;
    VmResult result;
    TrapCode trap = VM_TRAP_NONE;

    memset(&vm, 0, sizeof(vm));
    memset(&result, 0, sizeof(result));
    vm.mod = module;
    vm.source_path = source_path;
    if (module == NULL || module->nfuncs == 0 || module->funcs == NULL ||
        module->main_index >= module->nfuncs) {
        trap = VM_TRAP_R0000;
        goto setup_fail;
    }
    {
        TrapCode ctrap = VM_TRAP_NONE;
        VmModuleRef *ref = vm_module_clone(module, &ctrap);
        if (ref == NULL) {
            trap = ctrap == VM_TRAP_NONE ? VM_TRAP_R0000 : ctrap;
            goto setup_fail;
        }
        vm.mod = &ref->mod;
        vm.mod_ref = ref;
        module = vm.mod;
    }
    vm.frames = (Frame *)calloc(VM_MAX_CALL_DEPTH, sizeof(Frame));
    vm.stack = (Value *)calloc(VM_INITIAL_STACK, sizeof(Value));
    if (vm.frames == NULL || vm.stack == NULL) {
        trap = VM_TRAP_R0000;
        goto setup_fail;
    }
    vm.stack_cap = VM_INITIAL_STACK;
    if (!vm_tls_init(&vm)) {
        trap = VM_TRAP_R0000;
        goto setup_fail;
    }

    if (module->init_index != UINT32_MAX) {
        result = vm_run_phase(&vm, module->init_index, false);
        if (result.trapped) {
            goto done;
        }
    }
    {
        int32_t main_exit;
        result = vm_run_phase(&vm, module->main_index, true);
        if (result.trapped) {
            goto done;
        }
        main_exit = result.exit_value;
        if (module->fini_index != UINT32_MAX) {
            VmResult fini_res = vm_run_phase(&vm, module->fini_index, false);
            if (fini_res.trapped) {
                result = fini_res;
                goto done;
            }
        }
        result.trapped = false;
        result.trap = VM_TRAP_NONE;
        result.exit_value = main_exit;
    }

done:
    if (result.trapped) {
        vm_free_owned_strs_on_trap(&vm);
    }
    vm_cleanup(&vm);
    vm_module_release(vm.mod_ref);
    return result;

setup_fail:
    {
        vm_cleanup(&vm);
        vm_module_release(vm.mod_ref);
        result.trapped = true;
        result.trap = trap;
        result.exit_value = 0;
        rt_emit_trap_report(vm_rt_trap(trap), NULL, NULL, 0, 0);
        return result;
    }
}
