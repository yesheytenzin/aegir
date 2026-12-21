#ifndef AEGIR_RUNTIME_RT_H
#define AEGIR_RUNTIME_RT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Public runtime ABI (versioned). Generated release programs and the
 * development VM both link this runtime. See docs/internals/abi.md. */
#define AEGIR_RT_ABI_VERSION 4u

#if defined(__GNUC__) || defined(__clang__)
#define AEGIR_RT_NORETURN __attribute__((noreturn))
#define AEGIR_RT_THREAD_LOCAL __thread
#else
#define AEGIR_RT_NORETURN _Noreturn
#define AEGIR_RT_THREAD_LOCAL _Thread_local
#endif

typedef enum RtTrap {
    RT_TRAP_R0000 = 0,
    RT_TRAP_R0001_DIV,
    RT_TRAP_R0001_MOD,
    RT_TRAP_R0002,
    RT_TRAP_R0003,
    RT_TRAP_R0004,
    RT_TRAP_R0005,
    RT_TRAP_R0006,
    RT_TRAP_R0007,
    RT_TRAP_R0008,
    RT_TRAP_R0009,
    RT_TRAP_R0010,
    RT_TRAP_R0011,
    RT_TRAP_R0012,
    RT_TRAP_R0013
} RtTrap;

const char *rt_trap_message(RtTrap trap);
/* Print the exact trap line to stderr, flush stdout, and _Exit(101). */
AEGIR_RT_NORETURN void rt_trap(RtTrap trap);
AEGIR_RT_NORETURN void rt_trap_detail(RtTrap trap, const char *detail);

/* Deterministic trap report support. A frame describes one active Aegir
 * activation; frames[0] is the innermost frame. nframes is the number of
 * entries present in frames (already capped); total_frames is the true
 * activation depth for the truncation marker. */
#define RT_MAX_FRAMES 1024u
#define RT_REPORT_MAX_FRAMES 32u
typedef struct RtTrapFrame {
    const char *file;
    const char *func;
    uint32_t func_len;
    uint32_t line;
    uint32_t col;
} RtTrapFrame;
void rt_emit_trap_report(RtTrap trap, const char *detail,
                         const RtTrapFrame *frames, size_t nframes,
                         size_t total_frames);

/* Unbuffered, thread-safe stdout primitives. Return false on write error. */
bool rt_write_stdout(const void *data, size_t len);
bool rt_write_stderr(const void *data, size_t len);
void rt_print_i32(int32_t v);
void rt_print_i64(int64_t v);
void rt_print_u32(uint32_t v);
void rt_print_u64(uint64_t v);
void rt_print_str(const uint8_t *data, uint32_t len);
void rt_print_bool(bool v);
void rt_print_nl(void);

/* Allocator hooks (default malloc/free wrapper, thread-safe, overflow and
 * NULL checked). rt_alloc(0) behaves as a non-NULL 0-byte allocation.
 * rt_alloc_checked never returns NULL; it traps R0000 on failure. */
typedef void *(*rt_alloc_fn)(size_t size, void *ctx);
typedef void (*rt_free_fn)(void *ptr, void *ctx);
void rt_set_allocator(rt_alloc_fn alloc_fn, rt_free_fn free_fn, void *ctx);
void *rt_alloc(size_t size);
void *rt_calloc(size_t count, size_t size);
void rt_free(void *ptr);
void *rt_alloc_checked(size_t size);
uint64_t rt_alloc_count(void);
uint64_t rt_free_count(void);
uint64_t rt_alloc_bytes(void);

/* Checked raw-memory/string helpers (never assume NUL termination). */
typedef struct RtString {
    const uint8_t *data;
    uint32_t len;
} RtString;

/* Compute [lo, hi) bounds against len with overflow checks. Returns false if
 * the slice is out of range. On success writes the bounds through out_lo and
 * out_hi when non-NULL. */
bool rt_slice_checked(uint64_t lo, uint64_t hi, uint64_t len, uint64_t *out_lo,
                      uint64_t *out_hi);

/* Copy a length-delimited byte string into dst and NUL-terminate it. Returns
 * false if cap < len + 1 or if len does not fit in size_t. */
bool rt_cstr(char *dst, size_t cap, const uint8_t *src, uint32_t len);

/* Checked arithmetic and bit-conversion helpers used by generated C
 * (static inline so the system C compiler can optimize them in place). */
extern AEGIR_RT_THREAD_LOCAL uint32_t rt_call_depth;
extern AEGIR_RT_THREAD_LOCAL RtTrapFrame rt_frames[RT_MAX_FRAMES];

static inline void rt_frame_enter(const char *func, const char *file) {
    RtTrapFrame *f;
    if (rt_call_depth >= RT_MAX_FRAMES) {
        rt_trap(RT_TRAP_R0003);
    }
    f = &rt_frames[rt_call_depth];
    f->file = file;
    f->func = func;
    f->func_len = (uint32_t)strlen(func);
    f->line = 0u;
    f->col = 0u;
    rt_call_depth++;
}

static inline void rt_frame_leave(void) {
    if (rt_call_depth > 0u) {
        rt_call_depth--;
    }
}

static inline void rt_set_loc(uint32_t line, uint32_t col) {
    if (rt_call_depth > 0u) {
        RtTrapFrame *f = &rt_frames[rt_call_depth - 1u];
        f->line = line;
        f->col = col;
    }
}

static inline int32_t rt_add_i32(int32_t a, int32_t b) {
    int64_t r = (int64_t)a + (int64_t)b;
    if (r < INT32_MIN || r > INT32_MAX) {
        rt_trap(RT_TRAP_R0002);
    }
    return (int32_t)r;
}

static inline int32_t rt_sub_i32(int32_t a, int32_t b) {
    int64_t r = (int64_t)a - (int64_t)b;
    if (r < INT32_MIN || r > INT32_MAX) {
        rt_trap(RT_TRAP_R0002);
    }
    return (int32_t)r;
}

static inline int32_t rt_mul_i32(int32_t a, int32_t b) {
    int64_t r = (int64_t)a * (int64_t)b;
    if (r < INT32_MIN || r > INT32_MAX) {
        rt_trap(RT_TRAP_R0002);
    }
    return (int32_t)r;
}

static inline int32_t rt_div_i32(int32_t a, int32_t b) {
    if (b == 0) {
        rt_trap(RT_TRAP_R0001_DIV);
    }
    if (a == INT32_MIN && b == -1) {
        rt_trap(RT_TRAP_R0002);
    }
    return a / b;
}

static inline int32_t rt_mod_i32(int32_t a, int32_t b) {
    if (b == 0) {
        rt_trap(RT_TRAP_R0001_MOD);
    }
    if (a == INT32_MIN && b == -1) {
        rt_trap(RT_TRAP_R0002);
    }
    return a % b;
}

static inline int32_t rt_neg_i32(int32_t a) {
    if (a == INT32_MIN) {
        rt_trap(RT_TRAP_R0002);
    }
    return -a;
}

static inline int64_t rt_add_i64(int64_t a, int64_t b) {
    int64_t r;
    if (__builtin_add_overflow(a, b, &r)) {
        rt_trap(RT_TRAP_R0002);
    }
    return r;
}

static inline int64_t rt_sub_i64(int64_t a, int64_t b) {
    int64_t r;
    if (__builtin_sub_overflow(a, b, &r)) {
        rt_trap(RT_TRAP_R0002);
    }
    return r;
}

static inline int64_t rt_mul_i64(int64_t a, int64_t b) {
    int64_t r;
    if (__builtin_mul_overflow(a, b, &r)) {
        rt_trap(RT_TRAP_R0002);
    }
    return r;
}

static inline int64_t rt_div_i64(int64_t a, int64_t b) {
    if (b == 0) {
        rt_trap(RT_TRAP_R0001_DIV);
    }
    if (a == INT64_MIN && b == -1) {
        rt_trap(RT_TRAP_R0002);
    }
    return a / b;
}

static inline int64_t rt_mod_i64(int64_t a, int64_t b) {
    if (b == 0) {
        rt_trap(RT_TRAP_R0001_MOD);
    }
    if (a == INT64_MIN && b == -1) {
        rt_trap(RT_TRAP_R0002);
    }
    return a % b;
}

static inline int64_t rt_neg_i64(int64_t a) {
    if (a == INT64_MIN) {
        rt_trap(RT_TRAP_R0002);
    }
    return -a;
}

static inline uint32_t rt_div_u32(uint32_t a, uint32_t b) {
    if (b == 0u) {
        rt_trap(RT_TRAP_R0001_DIV);
    }
    return a / b;
}

static inline uint32_t rt_mod_u32(uint32_t a, uint32_t b) {
    if (b == 0u) {
        rt_trap(RT_TRAP_R0001_MOD);
    }
    return a % b;
}

static inline uint64_t rt_div_u64(uint64_t a, uint64_t b) {
    if (b == 0u) {
        rt_trap(RT_TRAP_R0001_DIV);
    }
    return a / b;
}

static inline uint64_t rt_mod_u64(uint64_t a, uint64_t b) {
    if (b == 0u) {
        rt_trap(RT_TRAP_R0001_MOD);
    }
    return a % b;
}

static inline int32_t rt_bits_i32(uint32_t raw) {
    int32_t v;
    memcpy(&v, &raw, sizeof(v));
    return v;
}

static inline int64_t rt_bits_i64(uint64_t raw) {
    int64_t v;
    memcpy(&v, &raw, sizeof(v));
    return v;
}

/* Bitwise shifts. The shift count must be in 0..width-1; an out-of-range or
 * negative count traps R0002. Left shifts discard high bits; signed right
 * shifts are arithmetic and unsigned right shifts are logical. */
static inline int32_t rt_shl_i32(int32_t a, int32_t b) {
    if (b < 0 || b >= 32) {
        rt_trap(RT_TRAP_R0002);
    }
    return rt_bits_i32((uint32_t)a << (uint32_t)b);
}

static inline int64_t rt_shl_i64(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) {
        rt_trap(RT_TRAP_R0002);
    }
    return rt_bits_i64((uint64_t)a << (uint32_t)b);
}

static inline uint32_t rt_shl_u32(uint32_t a, uint32_t b) {
    if (b >= 32u) {
        rt_trap(RT_TRAP_R0002);
    }
    return a << b;
}

static inline uint64_t rt_shl_u64(uint64_t a, uint64_t b) {
    if (b >= 64u) {
        rt_trap(RT_TRAP_R0002);
    }
    return a << b;
}

static inline int32_t rt_shr_i32(int32_t a, int32_t b) {
    uint32_t u = (uint32_t)a;
    uint32_t k;
    uint32_t r;
    if (b < 0 || b >= 32) {
        rt_trap(RT_TRAP_R0002);
    }
    k = (uint32_t)b;
    if (k == 0u) {
        r = u;
    } else if ((u >> 31) != 0u) {
        r = (u >> k) | (UINT32_MAX << (32u - k));
    } else {
        r = u >> k;
    }
    return rt_bits_i32(r);
}

static inline int64_t rt_shr_i64(int64_t a, int64_t b) {
    uint64_t u = (uint64_t)a;
    uint32_t k;
    uint64_t r;
    if (b < 0 || b >= 64) {
        rt_trap(RT_TRAP_R0002);
    }
    k = (uint32_t)b;
    if (k == 0u) {
        r = u;
    } else if ((u >> 63) != 0u) {
        r = (u >> k) | (UINT64_MAX << (64u - k));
    } else {
        r = u >> k;
    }
    return rt_bits_i64(r);
}

static inline uint32_t rt_shr_u32(uint32_t a, uint32_t b) {
    if (b >= 32u) {
        rt_trap(RT_TRAP_R0002);
    }
    return a >> b;
}

static inline uint64_t rt_shr_u64(uint64_t a, uint64_t b) {
    if (b >= 64u) {
        rt_trap(RT_TRAP_R0002);
    }
    return a >> b;
}

/* Concurrency primitives (1:1 OS threads, C11 atomics, pthread mutex/cond). */
typedef struct RtChan RtChan;
typedef struct RtMutex RtMutex;
typedef struct RtAtomic RtAtomic;
typedef struct RtThread RtThread;
typedef void (*rt_thread_entry)(void *arg);

/* capacity <= 0 creates an unbounded channel; capacity > 0 creates a bounded
 * channel holding up to capacity i64 messages. */
RtChan *rt_chan_create(int32_t capacity);
/* Blocks while full. Returns false immediately if the channel is closed. */
bool rt_chan_send(RtChan *chan, int64_t value);
/* Blocks while empty and open. Returns true and stores *out when a message is
 * received; returns false once the channel is closed and drained. */
bool rt_chan_recv(RtChan *chan, int64_t *out);
void rt_chan_close(RtChan *chan);

RtMutex *rt_mutex_create(void);
void rt_mutex_lock(RtMutex *mutex);
void rt_mutex_unlock(RtMutex *mutex);

RtAtomic *rt_atomic_create(int64_t initial);
int64_t rt_atomic_load(RtAtomic *atomic);
void rt_atomic_store(RtAtomic *atomic, int64_t value);
int64_t rt_atomic_add(RtAtomic *atomic, int64_t delta);
int64_t rt_atomic_cas(RtAtomic *atomic, int64_t expected, int64_t desired);

RtThread *rt_thread_spawn(rt_thread_entry entry, void *arg);
void rt_thread_join(RtThread *thread);
void rt_thread_detach(RtThread *thread);

/* Dynamic value-slot buffer used by stdlib collections (buf builtin type).
 * Capacities are slot counts; storage reserves RT_BUF_SLOT_SIZE (16) bytes
 * per slot, enough for any Copy scalar (bool/i32/i64/u32/u64) or a 16-byte
 * str view. Accesses use the element width of T as their slot stride
 * (stride = sizeof(T), <= 16), so scalar collections stay compact while str
 * views fit in a single slot. All accesses to a buffer must use one element
 * type T (as guaranteed by Vec/Map/Set); mixing element types or widths is
 * outside the supported contract. Slots are bounds-checked on access
 * (R0010). Buffers and concatenated strings are tracked and released at
 * process exit if the program did not free them explicitly. */
#define RT_BUF_SLOT_SIZE 16u
typedef struct RtBuf {
    uint8_t *slots;
    uint64_t cap;
} RtBuf;
RtBuf *rt_buf_new(void);
void rt_buf_reserve(RtBuf *buf, int64_t capacity);
void rt_buf_free(RtBuf *buf);
void rt_buf_get(RtBuf *buf, int64_t index, void *dst, size_t size);
void rt_buf_set(RtBuf *buf, int64_t index, const void *src, size_t size);

/* Inline fast paths used by generated C. The exported functions above remain
 * the stable ABI entry points. */
static inline void rt_buf_get_fast(RtBuf *buf, int64_t index, void *dst,
                                   size_t size) {
    if (buf == NULL || dst == NULL || size == 0 || size > RT_BUF_SLOT_SIZE) {
        rt_trap(RT_TRAP_R0000);
    }
    /* A single unsigned compare rejects negative indices and >= capacity. */
    if ((uint64_t)index >= buf->cap) {
        rt_trap(RT_TRAP_R0010);
    }
    /* cap > 0 implies buf->slots != NULL (maintained by reserve/free). */
    memcpy(dst, buf->slots + (size_t)index * size, size);
}

static inline void rt_buf_set_fast(RtBuf *buf, int64_t index, const void *src,
                                   size_t size) {
    if (buf == NULL || src == NULL || size == 0 || size > RT_BUF_SLOT_SIZE) {
        rt_trap(RT_TRAP_R0000);
    }
    if ((uint64_t)index >= buf->cap) {
        rt_trap(RT_TRAP_R0010);
    }
    memcpy(buf->slots + (size_t)index * size, src, size);
}

/* String primitives (UTF-8 bytes; indexing is byte-based). */
int64_t rt_str_len(const uint8_t *ptr, uint32_t len);
int32_t rt_str_byte(const uint8_t *ptr, uint32_t len, int64_t index);
static inline int64_t rt_str_len_fast(const uint8_t *ptr, uint32_t len) {
    (void)ptr;
    return (int64_t)len;
}
static inline int32_t rt_str_byte_fast(const uint8_t *ptr, uint32_t len,
                                       int64_t index) {
    if (index < 0 || (uint64_t)index >= (uint64_t)len || ptr == NULL) {
        rt_trap(RT_TRAP_R0011);
    }
    return (int32_t)ptr[(size_t)index];
}
void rt_str_slice(const uint8_t *ptr, uint32_t len, int64_t start,
                  int64_t count, const uint8_t **out_ptr,
                  uint32_t *out_len);
void rt_str_concat(const uint8_t *a_ptr, uint32_t a_len,
                   const uint8_t *b_ptr, uint32_t b_len,
                   const uint8_t **out_ptr, uint32_t *out_len);
bool rt_str_eq(const uint8_t *a_ptr, uint32_t a_len,
               const uint8_t *b_ptr, uint32_t b_len);
void rt_assert(bool cond);

/* Process arguments (program arguments exclude argv[0]) and bounded file
 * primitives used by the self-hosting bootstrap lane. Paths and data are
 * length-delimited byte spans; embedded NUL bytes in paths are rejected. */
void rt_set_program_args(int argc, char **argv);
int32_t rt_arg_count(void);
void rt_arg_at(int32_t index, const uint8_t **data, uint32_t *len);
bool rt_fs_read_file(const uint8_t *path, uint32_t path_len,
                     const uint8_t **out_data, uint32_t *out_len);
bool rt_fs_write_file(const uint8_t *path, uint32_t path_len,
                      const uint8_t *data, uint32_t data_len);
bool rt_fs_exists(const uint8_t *path, uint32_t path_len);

#endif
