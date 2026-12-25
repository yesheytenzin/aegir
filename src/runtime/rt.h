#ifndef AEGIR_RUNTIME_RT_H
#define AEGIR_RUNTIME_RT_H

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Public runtime ABI (versioned). Generated release programs and the
 * development VM both link this runtime. See docs/internals/abi.md. */
#define AEGIR_RT_ABI_VERSION 7u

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
    RT_TRAP_R0013,
    RT_TRAP_R0014,
    RT_TRAP_R0015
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

/* Typed catchable exception state (prelude Error: variant 0 Message(str),
 * variant 1 Code(i64)). Each thread owns independent pending state; a
 * spawned thread's uncaught exception is stored on its thread handle and
 * re-raised deterministically in the joining/awaiting thread. */
typedef struct RtException {
    uint32_t tag;
    const uint8_t *str;
    uint32_t str_len;
    int64_t i64;
} RtException;
/* Helpers that touch thread-locals and may be used after a stackful task
 * resumes on another thread. AArch64 compilers keep the thread pointer in a
 * register across calls, so there they must not be inlined. */
#if defined(__aarch64__) && defined(__GNUC__)
#define AEGIR_RT_TLS_INLINE static __attribute__((noinline, unused))
#else
#define AEGIR_RT_TLS_INLINE static inline
#endif
extern AEGIR_RT_THREAD_LOCAL RtException rt_exception;
extern AEGIR_RT_THREAD_LOCAL bool rt_exception_pending;
AEGIR_RT_TLS_INLINE bool rt_exc_pending(void) { return rt_exception_pending; }
void rt_exc_throw_str(uint32_t tag, const uint8_t *ptr, uint32_t len);
void rt_exc_throw_i64(uint32_t tag, int64_t value);
RtException rt_exc_take(void);
void rt_exc_clear(void);

/* Structured exception backtrace context captured at throw time (innermost
 * frame first, capped at 32 with a true activation count). It is preserved
 * through propagation and across join/await, and is emitted as frame lines
 * after the R0015 first line when the exception is uncaught. */
#define RT_EXC_MAX_FRAMES 32u
typedef struct RtExcFrame {
    const char *file;
    uint32_t line;
    uint32_t col;
    char func[64];
    uint32_t func_len;
} RtExcFrame;
extern AEGIR_RT_THREAD_LOCAL RtExcFrame rt_exc_frames[RT_EXC_MAX_FRAMES];
extern AEGIR_RT_THREAD_LOCAL uint32_t rt_exc_nframes;
extern AEGIR_RT_THREAD_LOCAL uint32_t rt_exc_total_frames;
void rt_exc_capture_frames(void);
void rt_exc_set_frames(const RtExcFrame *frames, uint32_t nframes,
                       uint32_t total_frames);
/* Report an uncaught exception (R0015) using the current exception frames. */
AEGIR_RT_NORETURN void rt_exc_trap_uncaught(void);
/* Native generated code enables trap-report frame lines when --trap-frames
 * or -O0 is active; exception backtraces are captured independently. */
extern AEGIR_RT_THREAD_LOCAL bool rt_trap_report_frames;
static inline void rt_set_trap_report_frames(bool enabled) {
    rt_trap_report_frames = enabled;
}

/* Unbuffered, thread-safe stdout primitives. Return false on write error. */
bool rt_write_stdout(const void *data, size_t len);
bool rt_write_stderr(const void *data, size_t len);
void rt_print_i32(int32_t v);
void rt_print_i64(int64_t v);
void rt_print_u32(uint32_t v);
void rt_print_u64(uint64_t v);
void rt_print_str(const uint8_t *data, uint32_t len);
void rt_print_bool(bool v);
void rt_print_f32(float v);
void rt_print_f64(double v);
void rt_print_nl(void);

/* Deterministic formatting shared by print builtins, string interpolation,
 * and optimizer folding. Returns the byte length written (0 on formatting
 * failure). Canonical text matches spec §04.4. */
size_t rt_format_bool(bool v, char *buf, size_t cap);
size_t rt_format_i32(int32_t v, char *buf, size_t cap);
size_t rt_format_i64(int64_t v, char *buf, size_t cap);
size_t rt_format_u32(uint32_t v, char *buf, size_t cap);
size_t rt_format_u64(uint64_t v, char *buf, size_t cap);
size_t rt_format_f32(float v, char *buf, size_t cap);
size_t rt_format_f64(double v, char *buf, size_t cap);

/* Allocator hooks (default malloc/free wrapper, thread-safe, overflow and
 * NULL checked). rt_alloc(0) behaves as a non-NULL 0-byte allocation.
 * rt_alloc_checked never returns NULL; it traps R0000 on failure. */
typedef void *(*rt_alloc_fn)(size_t size, void *ctx);
typedef void (*rt_free_fn)(void *ptr, void *ctx);
void rt_set_allocator(rt_alloc_fn alloc_fn, rt_free_fn free_fn, void *ctx);
/* Per-thread allocator hooks. When installed on a thread, runtime allocation
 * entry points on that thread route through the per-thread hooks instead of
 * the process-wide hooks. rt_thread_allocator_get reports the installed
 * hooks (NULL when the per-thread allocator is inactive);
 * rt_thread_allocator_reset removes them and zeroes per-thread counters. */
void rt_thread_allocator_set(rt_alloc_fn alloc_fn, rt_free_fn free_fn,
                             void *ctx);
void rt_thread_allocator_get(rt_alloc_fn *alloc_fn, rt_free_fn *free_fn,
                             void **ctx);
void rt_thread_allocator_reset(void);
void rt_thread_allocator_enable(void);
bool rt_thread_allocator_active(void);
uint64_t rt_thread_alloc_count(void);
uint64_t rt_thread_alloc_bytes(void);
void *rt_alloc(size_t size);
void *rt_calloc(size_t count, size_t size);
void rt_free(void *ptr);
void *rt_alloc_checked(size_t size);
/* Zeroed tracked allocation for boxed recursive aggregate bodies (reclaimed
 * at process exit via the runtime's tracked-object cleanup). Traps R0013 on
 * allocation failure. */
void *rt_box_alloc(size_t size);
/* Freeable zeroed allocation for owned recursive aggregate bodies. */
void *rt_box_alloc_owned(size_t size);
void rt_box_free(void *ptr);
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

AEGIR_RT_TLS_INLINE void rt_frame_enter(const char *func, const char *file) {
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

AEGIR_RT_TLS_INLINE void rt_frame_leave(void) {
    if (rt_call_depth > 0u) {
        rt_call_depth--;
    }
}

AEGIR_RT_TLS_INLINE void rt_set_loc(uint32_t line, uint32_t col) {
    if (rt_call_depth > 0u) {
        RtTrapFrame *f = &rt_frames[rt_call_depth - 1u];
        f->line = line;
        f->col = col;
    }
}

/* Out-of-line wrappers for the direct machine-code backend, whose emitted
 * code cannot inline the header helpers above. Additive ABI surface. */
void rt_native_frame_enter(const char *func, const char *file);
void rt_native_frame_leave(void);
void rt_native_set_loc(uint32_t line, uint32_t col);
bool rt_exc_pending_any(void);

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

/* IEEE-754 binary32/binary64 helpers used by generated C, the VM, and the
 * optimizer. Floating arithmetic never traps: division by zero yields IEEE
 * infinities/NaN; NaN results are canonicalized so behavior is
 * deterministic across hosts/backends. Sign bits (including -0.0) follow
 * IEEE rules. */
static inline uint32_t rt_f32_bits(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

static inline float rt_f32_from_bits(uint32_t bits) {
    float v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static inline uint64_t rt_f64_bits(double v) {
    uint64_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

static inline double rt_f64_from_bits(uint64_t bits) {
    double v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static inline float rt_f32_nan(void) {
    return rt_f32_from_bits(UINT32_C(0x7FC00000));
}

static inline double rt_f64_nan(void) {
    return rt_f64_from_bits(UINT64_C(0x7FF8000000000000));
}

static inline float rt_neg_f32(float a) {
    return rt_f32_from_bits(rt_f32_bits(a) ^ UINT32_C(0x80000000));
}

static inline double rt_neg_f64(double a) {
    return rt_f64_from_bits(rt_f64_bits(a) ^ UINT64_C(0x8000000000000000));
}

static inline float rt_add_f32(float a, float b) {
    float r = a + b;
    return isnan(r) ? rt_f32_nan() : r;
}

static inline float rt_sub_f32(float a, float b) {
    float r = a - b;
    return isnan(r) ? rt_f32_nan() : r;
}

static inline float rt_mul_f32(float a, float b) {
    float r = a * b;
    return isnan(r) ? rt_f32_nan() : r;
}

static inline float rt_div_f32(float a, float b) {
    if (b == 0.0f) {
        if (isnan(a) || a == 0.0f) {
            return rt_f32_nan();
        }
        return ((rt_f32_bits(a) ^ rt_f32_bits(b)) & UINT32_C(0x80000000)) != 0u
                   ? -INFINITY
                   : INFINITY;
    }
    {
        float r = a / b;
        return isnan(r) ? rt_f32_nan() : r;
    }
}

static inline double rt_add_f64(double a, double b) {
    double r = a + b;
    return isnan(r) ? rt_f64_nan() : r;
}

static inline double rt_sub_f64(double a, double b) {
    double r = a - b;
    return isnan(r) ? rt_f64_nan() : r;
}

static inline double rt_mul_f64(double a, double b) {
    double r = a * b;
    return isnan(r) ? rt_f64_nan() : r;
}

static inline double rt_div_f64(double a, double b) {
    if (b == 0.0) {
        if (isnan(a) || a == 0.0) {
            return rt_f64_nan();
        }
        return ((rt_f64_bits(a) ^ rt_f64_bits(b)) &
                UINT64_C(0x8000000000000000)) != 0u
                   ? -INFINITY
                   : INFINITY;
    }
    {
        double r = a / b;
        return isnan(r) ? rt_f64_nan() : r;
    }
}

static inline int32_t rt_f64_to_i32(double v) {
    if (isnan(v)) {
        return 0;
    }
    if (v < -2147483648.0) {
        return INT32_MIN;
    }
    if (v > 2147483647.0) {
        return INT32_MAX;
    }
    return (int32_t)v;
}

static inline uint32_t rt_f64_to_u32(double v) {
    if (isnan(v) || v < 0.0) {
        return 0u;
    }
    if (v > 4294967295.0) {
        return UINT32_MAX;
    }
    return (uint32_t)v;
}

static inline int64_t rt_f64_to_i64(double v) {
    if (isnan(v)) {
        return 0;
    }
    if (v >= 9223372036854775808.0) {
        return INT64_MAX;
    }
    if (v < -9223372036854775808.0) {
        return INT64_MIN;
    }
    return (int64_t)v;
}

static inline uint64_t rt_f64_to_u64(double v) {
    if (isnan(v) || v <= 0.0) {
        return 0u;
    }
    if (v >= 18446744073709551616.0) {
        return UINT64_MAX;
    }
    return (uint64_t)v;
}

static inline int32_t rt_f32_to_i32(float v) {
    return rt_f64_to_i32((double)v);
}

static inline uint32_t rt_f32_to_u32(float v) {
    return rt_f64_to_u32((double)v);
}

static inline int64_t rt_f32_to_i64(float v) {
    return rt_f64_to_i64((double)v);
}

static inline uint64_t rt_f32_to_u64(float v) {
    return rt_f64_to_u64((double)v);
}

static inline float rt_f32_from_i32(int32_t v) {
    return (float)v;
}

static inline float rt_f32_from_i64(int64_t v) {
    return (float)v;
}

static inline float rt_f32_from_u32(uint32_t v) {
    return (float)v;
}

static inline float rt_f32_from_u64(uint64_t v) {
    return (float)v;
}

static inline double rt_f64_from_i32(int32_t v) {
    return (double)v;
}

static inline double rt_f64_from_i64(int64_t v) {
    return (double)v;
}

static inline double rt_f64_from_u32(uint32_t v) {
    return (double)v;
}

static inline double rt_f64_from_u64(uint64_t v) {
    return (double)v;
}

static inline float rt_f32_from_f64(double v) {
    float r = (float)v;
    return isnan(r) ? rt_f32_nan() : r;
}

static inline double rt_f64_from_f32(float v) {
    double r = (double)v;
    return isnan(r) ? rt_f64_nan() : r;
}

/* Concurrency primitives (1:1 OS threads, C11 atomics, pthread mutex/cond). */
typedef struct RtChan RtChan;
typedef struct RtMutex RtMutex;
typedef struct RtAtomic RtAtomic;
typedef struct RtThread RtThread;

struct RtWaitNode;
struct RtAtomic {
    _Atomic uint64_t v64;
    _Atomic uint32_t v32;
    uint32_t width; /* 8, 32, or 64 */
    pthread_mutex_t wmu;
    pthread_cond_t wcond;
    uint64_t wake_gen;
    struct RtWaitNode *wait_tasks;
};
typedef void (*rt_thread_entry)(void *arg);

/* capacity <= 0 creates an unbounded channel; capacity > 0 creates a bounded
 * channel holding up to capacity messages. Messages are elem_size-byte
 * values copied into and out of internal storage. */
RtChan *rt_chan_create(int32_t capacity);
RtChan *rt_chan_create_typed(int32_t capacity, uint32_t elem_size);
bool rt_chan_send(RtChan *chan, int64_t value);
bool rt_chan_recv(RtChan *chan, int64_t *out);
bool rt_chan_send_bytes(RtChan *chan, const void *value);
bool rt_chan_recv_bytes(RtChan *chan, void *out);
bool rt_chan_try_send_bytes(RtChan *chan, const void *value);
bool rt_chan_try_recv_bytes(RtChan *chan, void *out);
void rt_chan_close(RtChan *chan);
bool rt_chan_is_closed(RtChan *chan);

/* Deterministic fair channel select. Each thread owns a TLS descriptor stack;
 * rt_select_begin pushes a frame, each add appends one arm in source order,
 * and rt_select_run pops the frame and returns the selected arm index. */
void rt_select_begin(void);
void rt_select_add_recv(RtChan *chan, void *out);
void rt_select_add_send(RtChan *chan, const void *value);
void rt_select_add_closed(RtChan *chan);
void rt_select_add_default(void);
int64_t rt_select_run(void);

RtMutex *rt_mutex_create(void);
RtMutex *rt_mutex_create_payload(size_t size, const void *initial);
void rt_mutex_lock(RtMutex *mutex);
void rt_mutex_unlock(RtMutex *mutex);
void rt_mutex_get(RtMutex *mutex, void *out);
void rt_mutex_swap(RtMutex *mutex, const void *in, void *out);

/* Module-global synchronization helpers used by generated C for non-scalar
 * mutable globals (a single process-wide lock serializes complete cell copies)
 * and sequentially consistent float/double atomic cells. */
void rt_global_lock(void);
void rt_global_unlock(void);
float rt_atomic_load_f32(const float *ptr);
void rt_atomic_store_f32(float *ptr, float value);
double rt_atomic_load_f64(const double *ptr);
void rt_atomic_store_f64(double *ptr, double value);

RtAtomic *rt_atomic_create(int64_t initial);
RtAtomic *rt_atomic_create_typed(uint64_t initial_bits, uint32_t width);
int64_t rt_atomic_load(RtAtomic *atomic);
void rt_atomic_store(RtAtomic *atomic, int64_t value);
int64_t rt_atomic_add(RtAtomic *atomic, int64_t delta);
int64_t rt_atomic_cas(RtAtomic *atomic, int64_t expected, int64_t desired);
/* Explicit memory orderings: 0 relaxed, 1 acquire, 2 release, 3 acq_rel,
 * 4 seq_cst. Loads accept 0/1/4, stores 0/2/4, RMW 0..4, fences 1..4. */
uint64_t rt_atomic_load_ord(RtAtomic *atomic, int32_t order);
void rt_atomic_store_ord(RtAtomic *atomic, uint64_t bits, int32_t order);
uint64_t rt_atomic_add_ord(RtAtomic *atomic, uint64_t delta, int32_t order);
uint64_t rt_atomic_cas_ord(RtAtomic *atomic, uint64_t expected,
                           uint64_t desired, int32_t order);
void rt_atomic_fence_ord(int32_t order);
/* Unchecked-gated futex-style wait/wake on the atomic word. */
bool rt_atomic_wait(RtAtomic *atomic, uint64_t expected, int64_t timeout_ms);
void rt_atomic_wake_one(RtAtomic *atomic);
void rt_atomic_wake_all(RtAtomic *atomic);

/* Inline atomic fast paths used by generated C so common 64/32/8-bit
 * operations lower to a single C11 atomic instruction after constant
 * width/order folding. The exported functions above remain the runtime
 * ABI for VM and out-of-line callers. */
static inline uint64_t rt_atomic_load_inl(RtAtomic *a, int32_t order,
                                          uint32_t width) {
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic load");
    }
    if (width == 64u) {
        switch (order) {
        case 0: return (uint64_t)atomic_load_explicit(&a->v64, memory_order_relaxed);
        case 1: return (uint64_t)atomic_load_explicit(&a->v64, memory_order_acquire);
        case 4: return (uint64_t)atomic_load_explicit(&a->v64, memory_order_seq_cst);
        default: break;
        }
    } else {
        uint32_t v;
        switch (order) {
        case 0: v = atomic_load_explicit(&a->v32, memory_order_relaxed); break;
        case 1: v = atomic_load_explicit(&a->v32, memory_order_acquire); break;
        case 4: v = atomic_load_explicit(&a->v32, memory_order_seq_cst); break;
        default: rt_trap_detail(RT_TRAP_R0000, "invalid atomic load ordering");
        }
        return (uint64_t)v & (width == 8u ? UINT64_C(0xFF) : UINT64_C(0xFFFFFFFF));
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic load ordering");
}

static inline void rt_atomic_store_inl(RtAtomic *a, uint64_t bits,
                                       int32_t order, uint32_t width) {
    uint64_t mask = width == 8u ? UINT64_C(0xFF) :
                    (width == 32u ? UINT64_C(0xFFFFFFFF) : UINT64_MAX);
    bits &= mask;
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic store");
    }
    if (width == 64u) {
        switch (order) {
        case 0: atomic_store_explicit(&a->v64, bits, memory_order_relaxed); return;
        case 2: atomic_store_explicit(&a->v64, bits, memory_order_release); return;
        case 4: atomic_store_explicit(&a->v64, bits, memory_order_seq_cst); return;
        default: break;
        }
    } else {
        uint32_t v = (uint32_t)bits;
        switch (order) {
        case 0: atomic_store_explicit(&a->v32, v, memory_order_relaxed); return;
        case 2: atomic_store_explicit(&a->v32, v, memory_order_release); return;
        case 4: atomic_store_explicit(&a->v32, v, memory_order_seq_cst); return;
        default: break;
        }
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic store ordering");
}

static inline uint64_t rt_atomic_add_inl(RtAtomic *a, uint64_t delta,
                                         int32_t order, uint32_t width) {
    uint64_t mask = width == 8u ? UINT64_C(0xFF) :
                    (width == 32u ? UINT64_C(0xFFFFFFFF) : UINT64_MAX);
    delta &= mask;
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic add");
    }
    if (width == 64u) {
        switch (order) {
        case 0: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_relaxed);
        case 1: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_acquire);
        case 2: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_release);
        case 3: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_acq_rel);
        case 4: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_seq_cst);
        default: break;
        }
    } else {
        uint32_t d = (uint32_t)delta;
        switch (order) {
        case 0: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_relaxed) & mask;
        case 1: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_acquire) & mask;
        case 2: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_release) & mask;
        case 3: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_acq_rel) & mask;
        case 4: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_seq_cst) & mask;
        default: break;
        }
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic add");
}

static inline uint64_t rt_atomic_cas_inl(RtAtomic *a, uint64_t expected,
                                         uint64_t desired, int32_t order,
                                         uint32_t width) {
    uint64_t mask = width == 8u ? UINT64_C(0xFF) :
                    (width == 32u ? UINT64_C(0xFFFFFFFF) : UINT64_MAX);
    expected &= mask;
    desired &= mask;
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic cas");
    }
    if (width == 64u) {
        uint64_t exp = expected;
        switch (order) {
        case 0: (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_relaxed, memory_order_relaxed); return exp;
        case 1: (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_acquire, memory_order_acquire); return exp;
        case 2: (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_release, memory_order_relaxed); return exp;
        case 3: (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_acq_rel, memory_order_acquire); return exp;
        case 4: (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_seq_cst, memory_order_seq_cst); return exp;
        default: break;
        }
    } else {
        uint32_t exp = (uint32_t)expected;
        uint32_t des = (uint32_t)desired;
        switch (order) {
        case 0: (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_relaxed, memory_order_relaxed); return (uint64_t)exp & mask;
        case 1: (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_acquire, memory_order_acquire); return (uint64_t)exp & mask;
        case 2: (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_release, memory_order_relaxed); return (uint64_t)exp & mask;
        case 3: (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_acq_rel, memory_order_acquire); return (uint64_t)exp & mask;
        case 4: (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_seq_cst, memory_order_seq_cst); return (uint64_t)exp & mask;
        default: break;
        }
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic cas");
}

RtThread *rt_thread_spawn(rt_thread_entry entry, void *arg);
void rt_thread_join(RtThread *thread);
void rt_thread_detach(RtThread *thread);
RtThread *rt_task_spawn(rt_thread_entry entry, void *arg);
void rt_task_set_workers(int32_t workers);
bool rt_task_cancel(RtThread *thread);
bool rt_task_cancelled(void);
bool rt_task_sleep_ms(int64_t ms);
void rt_thread_yield(void);

/* Stackful work-stealing task/timer helpers. */
int64_t rt_clock_now_ms(void);
int64_t rt_timer_after(int64_t ms);
bool rt_timer_expired(int64_t deadline_ms);
int64_t rt_timer_remaining_ms(int64_t deadline_ms);
bool rt_timer_wait(int64_t deadline_ms);
bool rt_task_await_timeout(RtThread *thread, int64_t timeout_ms);

/* Unchecked-gated raw memory/pointer primitives used by stdlib lock-free
 * nodes and generated raw-pointer operations. */
void *rt_raw_alloc(int64_t bytes);
void rt_raw_free(void *ptr);
uint64_t rt_ptr_addr(const void *ptr);
void *rt_ptr_from_addr(uint64_t addr);
int64_t rt_ptr_atomic_load(const void *ptr);
void rt_ptr_atomic_store(void *ptr, int64_t value);
int64_t rt_ptr_atomic_cas(void *ptr, int64_t expected, int64_t desired);
int64_t rt_ptr_atomic_add(void *ptr, int64_t delta);

/* Runtime thread-local storage slots: per-thread copies initialized lazily
 * from the template, reclaimed automatically when a thread exits. */
uint64_t rt_tls_create(size_t size, const void *init);
void *rt_tls_get(uint64_t slot);
void rt_tls_free(uint64_t slot);

/* Scoped threads: per-thread scope frames auto-join pending threads at scope
 * exit (also on early return/break/continue/? cleanup). */
void rt_scope_enter(void);
void rt_scope_track(RtThread *thread);
void rt_scope_exit(void);

/* Dynamic value-slot buffer used by stdlib collections (buf builtin type).
 * Capacities are slot counts. rt_buf_reserve_sized reserves slots of one
 * element size; rt_buf_reserve reserves RT_BUF_SLOT_SIZE (16) zeroed bytes per
 * slot, enough for any scalar or str. Accesses use sizeof(T) as their stride.
 * One element type per buffer is a precondition: only `unchecked` source can
 * reach these operations, and the collections keep their buffers private.
 * Slots are bounds-checked on access (R0010). rt_buf_free releases the storage
 * and leaves an empty handle that every copy may use again; rt_buf_release also
 * gives up the handle, so no copy may be used afterwards. Whatever is still
 * live is released at process exit. */
#define RT_BUF_SLOT_SIZE 16u
typedef struct RtBuf {
    uint8_t *slots;
    uint64_t cap;
} RtBuf;
RtBuf *rt_buf_new(void);
void rt_buf_reserve(RtBuf *buf, int64_t capacity);
void rt_buf_reserve_sized(RtBuf *buf, int64_t capacity, size_t elem_size);
void rt_buf_free(RtBuf *buf);
void rt_buf_release(RtBuf *buf);
void rt_buf_get(RtBuf *buf, int64_t index, void *dst, size_t size);
void rt_buf_set(RtBuf *buf, int64_t index, const void *src, size_t size);

/* Inline fast paths used by generated C. The exported functions above remain
 * the stable ABI entry points. */
static inline void rt_buf_get_fast(RtBuf *buf, int64_t index, void *dst,
                                   size_t size) {
    if (buf == NULL || dst == NULL || size == 0) {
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
    if (buf == NULL || src == NULL || size == 0) {
        rt_trap(RT_TRAP_R0000);
    }
    if ((uint64_t)index >= buf->cap) {
        rt_trap(RT_TRAP_R0010);
    }
    memcpy(buf->slots + (size_t)index * size, src, size);
}

/* FFI ownership and C-string marshalling helpers (additive, ABI 6).
 * rt_ffi_alloc returns zeroed C-owned bytes (free with rt_ffi_free); returns
 * NULL on failure or size overflow. rt_ffi_strlen returns the NUL-terminated
 * length of a C string (NULL -> 0). rt_ffi_str_copy copies a NUL-terminated C
 * string into process-lifetime runtime storage (max 65535 bytes; traps R0013
 * on oversize/allocation failure). rt_ffi_str_to_cstr allocates a NUL-
 * terminated copy of length-delimited bytes (returns NULL on embedded NUL or
 * allocation failure; free with rt_ffi_free). */
void *rt_ffi_alloc(uint64_t size);
void rt_ffi_free(void *ptr);
uint64_t rt_ffi_strlen(void *s);
void rt_ffi_str_copy(void *s, const uint8_t **out_ptr, uint32_t *out_len);
void *rt_ffi_str_to_cstr(const uint8_t *ptr, uint32_t len);
/* Exported allocator aliases matching the generated-header helper names. */
void *ag_alloc(uint64_t size);
void ag_free(void *ptr);

/* Raw pointer arithmetic: offset a pointer by n elements of elem_size with
 * null and overflow checks. Traps R0014 on NULL and R0002 on pointer offset
 * overflow. */
void *rt_ptr_add(const void *ptr, int64_t n, size_t elem_size);
/* Process-lifetime slice backing storage (tracked and freed at exit). Traps
 * R0013 on size overflow or allocation failure. Returns NULL for count == 0. */
void *rt_slice_alloc(uint64_t count, size_t elem_size);
/* Checked raw pointer load/store helpers with NULL trap R0014. The alignment
 * invariant is guaranteed by typed pointer construction (no misaligned
 * pointers are constructible in well-typed programs). */
void rt_ptr_check(const void *ptr);

/* String primitives (UTF-8 bytes; indexing is byte-based).
 * Heap-allocated strings carry a 16-byte RtStrHeader immediately before `ptr`
 * and set RT_STR_OWNED_BIT in `len`. Static literals and borrowed slices clear
 * bit 31 and are never freed. */
#define RT_STR_OWNED_BIT UINT32_C(0x80000000)
#define RT_STR_LEN_MASK  UINT32_C(0x7FFFFFFF)
typedef struct RtStrHeader {
    _Atomic uint32_t rc;
    uint32_t pad0;
    uint64_t pad1;
} RtStrHeader;
_Static_assert(sizeof(RtStrHeader) == 16u, "RtStrHeader must be 16 bytes");

void rt_str_free_slow(const uint8_t *ptr);
void rt_str_retain(const uint8_t *ptr, uint32_t len);
void rt_str_release(const uint8_t *ptr, uint32_t len);
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#endif
static inline void rt_str_retain_fast(const uint8_t *ptr, uint32_t len) {
    if ((len & RT_STR_OWNED_BIT) != 0u && ptr != NULL) {
        RtStrHeader *hdr = (RtStrHeader *)((uintptr_t)ptr -
                                           sizeof(RtStrHeader));
        (void)atomic_fetch_add_explicit(&hdr->rc, 1u, memory_order_relaxed);
    }
}
static inline void rt_str_release_fast(const uint8_t *ptr, uint32_t len) {
    if ((len & RT_STR_OWNED_BIT) != 0u && ptr != NULL) {
        RtStrHeader *hdr = (RtStrHeader *)((uintptr_t)ptr -
                                           sizeof(RtStrHeader));
        if (atomic_fetch_sub_explicit(&hdr->rc, 1u, memory_order_acq_rel) ==
            1u) {
            rt_str_free_slow(ptr);
        }
    }
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

int64_t rt_str_len(const uint8_t *ptr, uint32_t len);
int32_t rt_str_byte(const uint8_t *ptr, uint32_t len, int64_t index);
static inline int64_t rt_str_len_fast(const uint8_t *ptr, uint32_t len) {
    (void)ptr;
    return (int64_t)(len & RT_STR_LEN_MASK);
}
static inline int32_t rt_str_byte_fast(const uint8_t *ptr, uint32_t len,
                                       int64_t index) {
    uint32_t real_len = len & RT_STR_LEN_MASK;
    if (index < 0 || (uint64_t)index >= (uint64_t)real_len || ptr == NULL) {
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
/* Bytewise lexicographic comparison of unsigned UTF-8 bytes; returns <0, 0,
 * or >0 and never traps. */
int32_t rt_str_cmp(const uint8_t *a_ptr, uint32_t a_len,
                   const uint8_t *b_ptr, uint32_t b_len);
/* Interpolation scalar-to-str conversion: formats exactly like the matching
 * print builtin (§04.4) and allocates an exact-length fresh byte buffer.
 * Traps R0013 when formatting or allocation fails. */
void rt_str_from_bool(bool v, const uint8_t **out_ptr, uint32_t *out_len);
void rt_str_from_i32(int32_t v, const uint8_t **out_ptr, uint32_t *out_len);
void rt_str_from_i64(int64_t v, const uint8_t **out_ptr, uint32_t *out_len);
void rt_str_from_u32(uint32_t v, const uint8_t **out_ptr, uint32_t *out_len);
void rt_str_from_u64(uint64_t v, const uint8_t **out_ptr, uint32_t *out_len);
void rt_str_from_f32(float v, const uint8_t **out_ptr, uint32_t *out_len);
void rt_str_from_f64(double v, const uint8_t **out_ptr, uint32_t *out_len);
/* Format-specifier helpers (§01.12, §04.22): spec is a packed FormatSpec
 * (common/format.h); 0 is the canonical default format. rt_format_spec_*
 * renders into buf (returns 0 when cap is too small or the spec is invalid);
 * rt_str_fmt_* allocates one fresh exact-length buffer and traps R0013 on
 * allocation failure. */
size_t rt_format_spec_bool(bool v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_i32(int32_t v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_i64(int64_t v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_u32(uint32_t v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_u64(uint64_t v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_f32(float v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_f64(double v, uint64_t spec, char *buf, size_t cap);
size_t rt_format_spec_str(const uint8_t *data, uint32_t len, uint64_t spec,
                          char *buf, size_t cap);
void rt_str_fmt_bool(bool v, uint64_t spec, const uint8_t **out_ptr,
                     uint32_t *out_len);
void rt_str_fmt_i32(int32_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len);
void rt_str_fmt_i64(int64_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len);
void rt_str_fmt_u32(uint32_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len);
void rt_str_fmt_u64(uint64_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len);
void rt_str_fmt_f32(float v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len);
void rt_str_fmt_f64(double v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len);
void rt_str_fmt_str(const uint8_t *data, uint32_t len, uint64_t spec,
                    const uint8_t **out_ptr, uint32_t *out_len);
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
