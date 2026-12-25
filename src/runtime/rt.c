#include "runtime/rt.h"

#include "common/format.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <ucontext.h>

/* ------------------------------------------------------------------ */
/* Startup-independent thread-safe output and traps                    */
/* ------------------------------------------------------------------ */

static pthread_mutex_t rt_io_mu = PTHREAD_MUTEX_INITIALIZER;

static bool rt_write_all_fd(int fd, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

bool rt_write_stdout(const void *data, size_t len) {
    bool ok;
    if (len == 0) {
        return true;
    }
    if (data == NULL) {
        return false;
    }
    (void)pthread_mutex_lock(&rt_io_mu);
    ok = rt_write_all_fd(1, data, len);
    (void)pthread_mutex_unlock(&rt_io_mu);
    return ok;
}

bool rt_write_stderr(const void *data, size_t len) {
    bool ok;
    if (len == 0) {
        return true;
    }
    if (data == NULL) {
        return false;
    }
    (void)pthread_mutex_lock(&rt_io_mu);
    ok = rt_write_all_fd(2, data, len);
    (void)pthread_mutex_unlock(&rt_io_mu);
    return ok;
}

const char *rt_trap_message(RtTrap trap) {
    switch (trap) {
    case RT_TRAP_R0000: return "internal VM error";
    case RT_TRAP_R0001_DIV: return "division by zero";
    case RT_TRAP_R0001_MOD: return "modulo by zero";
    case RT_TRAP_R0002: return "integer overflow";
    case RT_TRAP_R0003: return "call depth limit exceeded";
    case RT_TRAP_R0004: return "thread creation failed";
    case RT_TRAP_R0005: return "external call unavailable in VM";
    case RT_TRAP_R0006: return "precondition failed";
    case RT_TRAP_R0007: return "postcondition failed";
    case RT_TRAP_R0008: return "loop invariant failed";
    case RT_TRAP_R0009: return "decreases violation";
    case RT_TRAP_R0010: return "array index out of bounds";
    case RT_TRAP_R0011: return "string index out of bounds";
    case RT_TRAP_R0012: return "assertion failed";
    case RT_TRAP_R0013: return "allocation failed";
    case RT_TRAP_R0014: return "null pointer dereference";
    case RT_TRAP_R0015: return "uncaught exception";
    default: return "internal VM error";
    }
}

static const char *rt_trap_code(RtTrap trap) {
    switch (trap) {
    case RT_TRAP_R0000: return "R0000";
    case RT_TRAP_R0001_DIV:
    case RT_TRAP_R0001_MOD: return "R0001";
    case RT_TRAP_R0002: return "R0002";
    case RT_TRAP_R0003: return "R0003";
    case RT_TRAP_R0004: return "R0004";
    case RT_TRAP_R0005: return "R0005";
    case RT_TRAP_R0006: return "R0006";
    case RT_TRAP_R0007: return "R0007";
    case RT_TRAP_R0008: return "R0008";
    case RT_TRAP_R0009: return "R0009";
    case RT_TRAP_R0010: return "R0010";
    case RT_TRAP_R0011: return "R0011";
    case RT_TRAP_R0012: return "R0012";
    case RT_TRAP_R0013: return "R0013";
    case RT_TRAP_R0014: return "R0014";
    case RT_TRAP_R0015: return "R0015";
    default: return "R0000";
    }
}

static void rt_write_report_unlocked(RtTrap trap, const char *detail,
                                     const RtTrapFrame *frames,
                                     size_t nframes, size_t total_frames) {
    char line[512];
    int n;
    size_t i;
    if (detail != NULL && detail[0] != '\0' && trap == RT_TRAP_R0000) {
        n = snprintf(line, sizeof(line), "runtime error[%s]: %s: %s\n",
                     rt_trap_code(trap), rt_trap_message(trap), detail);
    } else {
        n = snprintf(line, sizeof(line), "runtime error[%s]: %s\n",
                     rt_trap_code(trap), rt_trap_message(trap));
    }
    if (n > 0) {
        size_t len = (size_t)n;
        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        (void)rt_write_all_fd(2, line, len);
    }
    if (frames == NULL) {
        return;
    }
    if (nframes > RT_REPORT_MAX_FRAMES) {
        nframes = RT_REPORT_MAX_FRAMES;
    }
    for (i = 0; i < nframes; i++) {
        const RtTrapFrame *f = &frames[i];
        const char *file = (f->file != NULL && f->file[0] != '\0')
                               ? f->file : "<unknown>";
        const char *func = (f->func != NULL) ? f->func : "<unknown>";
        int flen = f->func != NULL ? (int)f->func_len : 8;
        if (func[0] == '\0' || flen <= 0) {
            func = "<unknown>";
            flen = 8;
        }
        n = snprintf(line, sizeof(line), "  at %s:%u:%u in %.*s\n",
                     file, (unsigned)f->line, (unsigned)f->col, flen, func);
        if (n > 0) {
            size_t len = (size_t)n;
            if (len >= sizeof(line)) {
                len = sizeof(line) - 1u;
            }
            (void)rt_write_all_fd(2, line, len);
        }
    }
    if (total_frames > nframes) {
        n = snprintf(line, sizeof(line), "  ... %zu more frames\n",
                     total_frames - nframes);
        if (n > 0) {
            size_t len = (size_t)n;
            if (len >= sizeof(line)) {
                len = sizeof(line) - 1u;
            }
            (void)rt_write_all_fd(2, line, len);
        }
    }
}

void rt_emit_trap_report(RtTrap trap, const char *detail,
                         const RtTrapFrame *frames, size_t nframes,
                         size_t total_frames) {
    (void)pthread_mutex_lock(&rt_io_mu);
    fflush(stdout);
    rt_write_report_unlocked(trap, detail, frames, nframes, total_frames);
    (void)pthread_mutex_unlock(&rt_io_mu);
}

AEGIR_RT_NORETURN void rt_trap_detail(RtTrap trap, const char *detail) {
    RtTrapFrame frames[RT_REPORT_MAX_FRAMES];
    size_t n = 0;
    size_t depth = (size_t)rt_call_depth;
    if (depth > RT_MAX_FRAMES) {
        depth = RT_MAX_FRAMES;
    }
    if (rt_trap_report_frames) {
        while (n < depth && n < RT_REPORT_MAX_FRAMES) {
            frames[n] = rt_frames[depth - 1u - n];
            n++;
        }
    } else {
        depth = 0;
    }
    (void)pthread_mutex_lock(&rt_io_mu);
    fflush(stdout);
    rt_write_report_unlocked(trap, detail, frames, n, depth);
    _Exit(101);
}

AEGIR_RT_NORETURN void rt_trap(RtTrap trap) {
    rt_trap_detail(trap, NULL);
}

void rt_native_frame_enter(const char *func, const char *file) {
    rt_frame_enter(func, file);
}

void rt_native_frame_leave(void) {
    rt_frame_leave();
}

void rt_native_set_loc(uint32_t line, uint32_t col) {
    rt_set_loc(line, col);
}

bool rt_exc_pending_any(void) {
    return rt_exc_pending();
}

static void rt_write_or_trap(const char *data, size_t len) {
    if (len > 0 && !rt_write_stdout(data, len)) {
        rt_trap_detail(RT_TRAP_R0000, "stdout write failed");
    }
}

void rt_print_i32(int32_t v) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId32, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        rt_trap_detail(RT_TRAP_R0000, "print formatting failed");
    }
    rt_write_or_trap(buf, (size_t)n);
}

void rt_print_i64(int64_t v) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRId64, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        rt_trap_detail(RT_TRAP_R0000, "print formatting failed");
    }
    rt_write_or_trap(buf, (size_t)n);
}

void rt_print_u32(uint32_t v) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRIu32, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        rt_trap_detail(RT_TRAP_R0000, "print formatting failed");
    }
    rt_write_or_trap(buf, (size_t)n);
}

void rt_print_u64(uint64_t v) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%" PRIu64, v);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        rt_trap_detail(RT_TRAP_R0000, "print formatting failed");
    }
    rt_write_or_trap(buf, (size_t)n);
}

void rt_print_str(const uint8_t *data, uint32_t len) {
    uint32_t real_len = len & RT_STR_LEN_MASK;
    if (real_len > 0 && data == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null string data");
    }
    rt_write_or_trap((const char *)data, (size_t)real_len);
}

void rt_print_bool(bool v) {
    if (v) {
        rt_write_or_trap("true", 4);
    } else {
        rt_write_or_trap("false", 5);
    }
}

size_t rt_format_bool(bool v, char *buf, size_t cap) {
    if (buf == NULL) {
        return 0;
    }
    if (v) {
        if (cap < 4u) {
            return 0;
        }
        memcpy(buf, "true", 4);
        return 4u;
    }
    if (cap < 5u) {
        return 0;
    }
    memcpy(buf, "false", 5);
    return 5u;
}

size_t rt_format_i32(int32_t v, char *buf, size_t cap) {
    int n;
    if (buf == NULL || cap == 0) {
        return 0;
    }
    n = snprintf(buf, cap, "%" PRId32, v);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

size_t rt_format_i64(int64_t v, char *buf, size_t cap) {
    int n;
    if (buf == NULL || cap == 0) {
        return 0;
    }
    n = snprintf(buf, cap, "%" PRId64, v);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

size_t rt_format_u32(uint32_t v, char *buf, size_t cap) {
    int n;
    if (buf == NULL || cap == 0) {
        return 0;
    }
    n = snprintf(buf, cap, "%" PRIu32, v);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

size_t rt_format_u64(uint64_t v, char *buf, size_t cap) {
    int n;
    if (buf == NULL || cap == 0) {
        return 0;
    }
    n = snprintf(buf, cap, "%" PRIu64, v);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

size_t rt_format_f32(float v, char *buf, size_t cap) {
    int n;
    if (buf == NULL || cap < 4u) {
        return 0;
    }
    if (isnan(v)) {
        memcpy(buf, "nan", 4);
        return 3u;
    }
    if (isinf(v)) {
        const char *s = ((rt_f32_bits(v) >> 31) != 0u) ? "-inf" : "inf";
        size_t len = strlen(s);
        if (cap < len + 1u) {
            return 0;
        }
        memcpy(buf, s, len + 1u);
        return len;
    }
    n = snprintf(buf, cap, "%.9g", (double)v);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

size_t rt_format_f64(double v, char *buf, size_t cap) {
    int n;
    if (buf == NULL || cap < 4u) {
        return 0;
    }
    if (isnan(v)) {
        memcpy(buf, "nan", 4);
        return 3u;
    }
    if (isinf(v)) {
        const char *s = ((rt_f64_bits(v) >> 63) != 0u) ? "-inf" : "inf";
        size_t len = strlen(s);
        if (cap < len + 1u) {
            return 0;
        }
        memcpy(buf, s, len + 1u);
        return len;
    }
    n = snprintf(buf, cap, "%.17g", v);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}

void rt_print_f32(float v) {
    char buf[64];
    size_t n = rt_format_f32(v, buf, sizeof(buf));
    if (n == 0) {
        rt_trap_detail(RT_TRAP_R0000, "print formatting failed");
    }
    rt_write_or_trap(buf, n);
}

void rt_print_f64(double v) {
    char buf[64];
    size_t n = rt_format_f64(v, buf, sizeof(buf));
    if (n == 0) {
        rt_trap_detail(RT_TRAP_R0000, "print formatting failed");
    }
    rt_write_or_trap(buf, n);
}

void rt_print_nl(void) {
    rt_write_or_trap("\n", 1);
}

/* ------------------------------------------------------------------ */
/* Allocator hooks                                                     */
/* ------------------------------------------------------------------ */

static pthread_mutex_t rt_alloc_mu = PTHREAD_MUTEX_INITIALIZER;
static rt_alloc_fn rt_alloc_hook = NULL;
static rt_free_fn rt_free_hook = NULL;
static void *rt_alloc_ctx = NULL;
static _Atomic bool rt_has_hooks = false;
static _Atomic uint64_t rt_allocs = 0;
static _Atomic uint64_t rt_frees = 0;
static _Atomic uint64_t rt_bytes = 0;

typedef struct RtThreadAllocator {
    bool active;
    rt_alloc_fn alloc_fn;
    rt_free_fn free_fn;
    void *ctx;
    uint64_t count;
    uint64_t bytes;
} RtThreadAllocator;

static AEGIR_RT_THREAD_LOCAL RtThreadAllocator rt_talloc = {false, NULL, NULL,
                                                             NULL, 0, 0};

static void *rt_default_alloc(size_t size, void *ctx) {
    (void)ctx;
    if (size == 0) {
        size = 1;
    }
    return malloc(size);
}

static void rt_default_free(void *ptr, void *ctx) {
    (void)ctx;
    free(ptr);
}

static void rt_current_free_hook(rt_free_fn *out_fn, void **out_ctx) {
    if (rt_talloc.active) {
        *out_fn = rt_talloc.free_fn != NULL ? rt_talloc.free_fn
                                            : rt_default_free;
        *out_ctx = rt_talloc.free_fn != NULL ? rt_talloc.ctx : NULL;
        return;
    }
    (void)pthread_mutex_lock(&rt_alloc_mu);
    *out_fn = rt_free_hook != NULL ? rt_free_hook : rt_default_free;
    *out_ctx = rt_free_hook != NULL ? rt_alloc_ctx : NULL;
    (void)pthread_mutex_unlock(&rt_alloc_mu);
}

void rt_set_allocator(rt_alloc_fn alloc_fn, rt_free_fn free_fn, void *ctx) {
    (void)pthread_mutex_lock(&rt_alloc_mu);
    rt_alloc_hook = alloc_fn;
    rt_free_hook = free_fn;
    rt_alloc_ctx = ctx;
    atomic_store_explicit(&rt_has_hooks,
                          alloc_fn != NULL || free_fn != NULL,
                          memory_order_release);
    (void)pthread_mutex_unlock(&rt_alloc_mu);
}

void rt_thread_allocator_set(rt_alloc_fn alloc_fn, rt_free_fn free_fn,
                             void *ctx) {
    rt_talloc.active = alloc_fn != NULL || free_fn != NULL;
    rt_talloc.alloc_fn = alloc_fn;
    rt_talloc.free_fn = free_fn;
    rt_talloc.ctx = ctx;
}

void rt_thread_allocator_get(rt_alloc_fn *alloc_fn, rt_free_fn *free_fn,
                             void **ctx) {
    if (alloc_fn != NULL) {
        *alloc_fn = rt_talloc.active ? rt_talloc.alloc_fn : NULL;
    }
    if (free_fn != NULL) {
        *free_fn = rt_talloc.active ? rt_talloc.free_fn : NULL;
    }
    if (ctx != NULL) {
        *ctx = rt_talloc.active ? rt_talloc.ctx : NULL;
    }
}

void rt_thread_allocator_reset(void) {
    rt_talloc.active = false;
    rt_talloc.alloc_fn = NULL;
    rt_talloc.free_fn = NULL;
    rt_talloc.ctx = NULL;
    rt_talloc.count = 0;
    rt_talloc.bytes = 0;
}

void rt_thread_allocator_enable(void) {
    rt_talloc.active = true;
    rt_talloc.alloc_fn = NULL;
    rt_talloc.free_fn = NULL;
    rt_talloc.ctx = NULL;
    rt_talloc.count = 0;
    rt_talloc.bytes = 0;
}

bool rt_thread_allocator_active(void) {
    return rt_talloc.active;
}

uint64_t rt_thread_alloc_count(void) {
    return rt_talloc.count;
}

uint64_t rt_thread_alloc_bytes(void) {
    return rt_talloc.bytes;
}

void *rt_alloc(size_t size) {
    rt_alloc_fn fn;
    void *ctx;
    void *p;
    size_t counted = size == 0 ? 1u : size;
    if (rt_talloc.active) {
        fn = rt_talloc.alloc_fn != NULL ? rt_talloc.alloc_fn
                                        : rt_default_alloc;
        ctx = rt_talloc.alloc_fn != NULL ? rt_talloc.ctx : NULL;
        p = fn(size, ctx);
        if (p != NULL) {
            rt_talloc.count++;
            rt_talloc.bytes += (uint64_t)counted;
            (void)atomic_fetch_add_explicit(&rt_allocs, 1u,
                                            memory_order_relaxed);
            (void)atomic_fetch_add_explicit(&rt_bytes, (uint64_t)counted,
                                            memory_order_relaxed);
        }
        return p;
    }
    if (!atomic_load_explicit(&rt_has_hooks, memory_order_acquire)) {
        p = rt_default_alloc(size, NULL);
        if (p != NULL) {
            (void)atomic_fetch_add_explicit(&rt_allocs, 1u,
                                            memory_order_relaxed);
            (void)atomic_fetch_add_explicit(&rt_bytes, (uint64_t)counted,
                                            memory_order_relaxed);
        }
        return p;
    }
    (void)pthread_mutex_lock(&rt_alloc_mu);
    fn = rt_alloc_hook != NULL ? rt_alloc_hook : rt_default_alloc;
    ctx = rt_alloc_ctx;
    p = fn(size, ctx);
    if (p != NULL) {
        (void)atomic_fetch_add_explicit(&rt_allocs, 1u,
                                        memory_order_relaxed);
        (void)atomic_fetch_add_explicit(&rt_bytes, (uint64_t)counted,
                                        memory_order_relaxed);
    }
    (void)pthread_mutex_unlock(&rt_alloc_mu);
    return p;
}

void *rt_calloc(size_t count, size_t size) {
    size_t total;
    void *p;
    if (count != 0 && size > SIZE_MAX / count) {
        return NULL;
    }
    total = count * size;
    p = rt_alloc(total);
    if (p != NULL) {
        memset(p, 0, total);
    }
    return p;
}

void rt_free(void *ptr) {
    rt_free_fn fn;
    void *ctx;
    if (ptr == NULL) {
        return;
    }
    if (rt_talloc.active) {
        fn = rt_talloc.free_fn != NULL ? rt_talloc.free_fn : rt_default_free;
        ctx = rt_talloc.free_fn != NULL ? rt_talloc.ctx : NULL;
        fn(ptr, ctx);
        (void)atomic_fetch_add_explicit(&rt_frees, 1u,
                                        memory_order_relaxed);
        return;
    }
    if (!atomic_load_explicit(&rt_has_hooks, memory_order_acquire)) {
        rt_default_free(ptr, NULL);
        (void)atomic_fetch_add_explicit(&rt_frees, 1u,
                                        memory_order_relaxed);
        return;
    }
    (void)pthread_mutex_lock(&rt_alloc_mu);
    fn = rt_free_hook != NULL ? rt_free_hook : rt_default_free;
    ctx = rt_alloc_ctx;
    fn(ptr, ctx);
    (void)atomic_fetch_add_explicit(&rt_frees, 1u, memory_order_relaxed);
    (void)pthread_mutex_unlock(&rt_alloc_mu);
}

void *rt_alloc_checked(size_t size) {
    void *p = rt_alloc(size);
    if (p == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    return p;
}

uint64_t rt_alloc_count(void) {
    return atomic_load_explicit(&rt_allocs, memory_order_relaxed);
}

uint64_t rt_free_count(void) {
    return atomic_load_explicit(&rt_frees, memory_order_relaxed);
}

uint64_t rt_alloc_bytes(void) {
    return atomic_load_explicit(&rt_bytes, memory_order_relaxed);
}

/* ------------------------------------------------------------------ */
/* Checked arithmetic and casts                                       */
/* ------------------------------------------------------------------ */

AEGIR_RT_THREAD_LOCAL uint32_t rt_call_depth = 0;
AEGIR_RT_THREAD_LOCAL RtTrapFrame rt_frames[RT_MAX_FRAMES];
AEGIR_RT_THREAD_LOCAL RtException rt_exception = {0, NULL, 0, 0};
AEGIR_RT_THREAD_LOCAL bool rt_exception_pending = false;
AEGIR_RT_THREAD_LOCAL bool rt_trap_report_frames = true;
AEGIR_RT_THREAD_LOCAL RtExcFrame rt_exc_frames[RT_EXC_MAX_FRAMES];
AEGIR_RT_THREAD_LOCAL uint32_t rt_exc_nframes = 0;
AEGIR_RT_THREAD_LOCAL uint32_t rt_exc_total_frames = 0;

void rt_exc_capture_frames(void) {
    size_t total = (size_t)rt_call_depth;
    size_t n = 0;
    if (total > RT_MAX_FRAMES) {
        total = RT_MAX_FRAMES;
    }
    rt_exc_total_frames = (uint32_t)total;
    while (n < total && n < RT_EXC_MAX_FRAMES) {
        const RtTrapFrame *src = &rt_frames[total - 1u - n];
        RtExcFrame *dst = &rt_exc_frames[n];
        uint32_t flen = src->func_len;
        size_t k;
        dst->file = src->file;
        dst->line = src->line;
        dst->col = src->col;
        if (flen > sizeof(dst->func) - 1u) {
            flen = (uint32_t)(sizeof(dst->func) - 1u);
        }
        for (k = 0; k < (size_t)flen; k++) {
            dst->func[k] = src->func != NULL ? src->func[k] : '\0';
        }
        dst->func[flen] = '\0';
        dst->func_len = flen;
        n++;
    }
    rt_exc_nframes = (uint32_t)n;
}

void rt_exc_set_frames(const RtExcFrame *frames, uint32_t nframes,
                       uint32_t total_frames) {
    uint32_t n = nframes;
    if (n > RT_EXC_MAX_FRAMES) {
        n = RT_EXC_MAX_FRAMES;
    }
    if (n > 0 && frames != NULL) {
        memcpy(rt_exc_frames, frames, (size_t)n * sizeof(RtExcFrame));
    }
    rt_exc_nframes = n;
    rt_exc_total_frames = total_frames;
}

static void rt_exc_clear_frames(void) {
    rt_exc_nframes = 0;
    rt_exc_total_frames = 0;
}

void rt_exc_throw_str(uint32_t tag, const uint8_t *ptr, uint32_t len) {
    RtException ex;
    if (rt_exception_pending) {
        rt_str_release_fast(rt_exception.str, rt_exception.str_len);
    }
    rt_exc_capture_frames();
    memset(&ex, 0, sizeof(ex));
    ex.tag = tag;
    ex.str = ptr;
    ex.str_len = len;
    rt_exception = ex;
    rt_exception_pending = true;
}

void rt_exc_throw_i64(uint32_t tag, int64_t value) {
    RtException ex;
    if (rt_exception_pending) {
        rt_str_release_fast(rt_exception.str, rt_exception.str_len);
    }
    rt_exc_capture_frames();
    memset(&ex, 0, sizeof(ex));
    ex.tag = tag;
    ex.i64 = value;
    rt_exception = ex;
    rt_exception_pending = true;
}

RtException rt_exc_take(void) {
    RtException ex = rt_exception;
    rt_exception_pending = false;
    memset(&rt_exception, 0, sizeof(rt_exception));
    rt_exc_clear_frames();
    return ex;
}

void rt_exc_clear(void) {
    if (rt_exception_pending) {
        rt_str_release_fast(rt_exception.str, rt_exception.str_len);
    }
    rt_exception_pending = false;
    memset(&rt_exception, 0, sizeof(rt_exception));
    rt_exc_clear_frames();
}

static void rt_exc_write_frame_lines(const RtExcFrame *frames, uint32_t n,
                                     uint32_t total) {
    char line[512];
    uint32_t i;
    if (frames == NULL) {
        return;
    }
    if (n > RT_EXC_MAX_FRAMES) {
        n = RT_EXC_MAX_FRAMES;
    }
    for (i = 0; i < n; i++) {
        const RtExcFrame *f = &frames[i];
        const char *file = (f->file != NULL && f->file[0] != '\0')
                               ? f->file : "<unknown>";
        const char *func = f->func_len > 0 ? f->func : "<unknown>";
        int flen = f->func_len > 0 ? (int)f->func_len : 8;
        int w = snprintf(line, sizeof(line), "  at %s:%u:%u in %.*s\n",
                         file, (unsigned)f->line, (unsigned)f->col, flen,
                         func);
        if (w > 0) {
            size_t len = (size_t)w;
            if (len >= sizeof(line)) {
                len = sizeof(line) - 1u;
            }
            (void)rt_write_all_fd(2, line, len);
        }
    }
    if (total > n) {
        int w = snprintf(line, sizeof(line), "  ... %u more frames\n",
                         (unsigned)(total - n));
        if (w > 0) {
            size_t len = (size_t)w;
            if (len >= sizeof(line)) {
                len = sizeof(line) - 1u;
            }
            (void)rt_write_all_fd(2, line, len);
        }
    }
}

AEGIR_RT_NORETURN void rt_exc_trap_uncaught(void) {
    RtExcFrame frames[RT_EXC_MAX_FRAMES];
    uint32_t n = rt_exc_nframes;
    uint32_t total = rt_exc_total_frames;
    if (n > RT_EXC_MAX_FRAMES) {
        n = RT_EXC_MAX_FRAMES;
    }
    if (n > 0) {
        memcpy(frames, rt_exc_frames, (size_t)n * sizeof(RtExcFrame));
    }
    (void)pthread_mutex_lock(&rt_io_mu);
    fflush(stdout);
    (void)rt_write_all_fd(
        2, "runtime error[R0015]: uncaught exception\n",
        sizeof("runtime error[R0015]: uncaught exception\n") - 1u);
    rt_exc_write_frame_lines(frames, n, total);
    (void)pthread_mutex_unlock(&rt_io_mu);
    _Exit(101);
}

/* ------------------------------------------------------------------ */
/* Checked byte helpers                                                */
/* ------------------------------------------------------------------ */

bool rt_slice_checked(uint64_t lo, uint64_t hi, uint64_t len, uint64_t *out_lo,
                      uint64_t *out_hi) {
    if (lo > hi || hi > len) {
        return false;
    }
    if (out_lo != NULL) {
        *out_lo = lo;
    }
    if (out_hi != NULL) {
        *out_hi = hi;
    }
    return true;
}

bool rt_cstr(char *dst, size_t cap, const uint8_t *src, uint32_t len) {
    if (dst == NULL) {
        return false;
    }
    if ((uint64_t)cap < (uint64_t)len + 1u) {
        return false;
    }
    if (len > 0) {
        if (src == NULL) {
            return false;
        }
        memcpy(dst, src, (size_t)len);
    }
    dst[len] = '\0';
    return true;
}

/* ------------------------------------------------------------------ */
/* Concurrency primitives                                              */
/* ------------------------------------------------------------------ */

/* A task that parks may resume on another OS thread. Compilers assume the
 * thread pointer never changes inside a function (AArch64 keeps it in a
 * register across calls), so code that can run after a park must not touch
 * thread-locals directly: it goes through RT_NOINLINE helpers, which recompute
 * the address on every call. */
#define RT_NOINLINE __attribute__((noinline))

typedef struct RtTask RtTask;
typedef struct RtWaitNode {
    RtTask *task;
    struct RtWaitNode *next;
    bool woken;
} RtWaitNode;

static AEGIR_RT_THREAD_LOCAL RtTask *rt_current_task = NULL;
static AEGIR_RT_THREAD_LOCAL ucontext_t *rt_current_worker_ctx = NULL;

/* Lexical select/scope nesting of the running thread or task. */
struct RtSelectCtx;
struct RtScopeFrame;
static AEGIR_RT_THREAD_LOCAL struct RtSelectCtx *rt_select_top = NULL;
static AEGIR_RT_THREAD_LOCAL uint32_t rt_select_depth = 0;
static AEGIR_RT_THREAD_LOCAL struct RtScopeFrame *rt_scope_top = NULL;
static AEGIR_RT_THREAD_LOCAL uint32_t rt_scope_depth = 0;

/* The running stackful task, or NULL on an ordinary thread. */
static RT_NOINLINE RtTask *rt_task_self(void) {
    return rt_current_task;
}

#if defined(AEGIR_CONFIG_ASAN)
static AEGIR_RT_THREAD_LOCAL bool rt_worker_switching = false;
/* Tell ASan which stack is running: called right before leaving one and right
 * after arriving on the other. */
extern void __sanitizer_start_switch_fiber(void **fake_stack_save,
                                           const void *bottom, size_t size);
extern void __sanitizer_finish_switch_fiber(void *fake_stack_save,
                                            const void **bottom_old,
                                            size_t *size_old);
#endif
#if defined(__SANITIZE_THREAD__)
extern void *__tsan_get_current_fiber(void);
extern void *__tsan_create_fiber(unsigned flags);
extern void __tsan_destroy_fiber(void *fiber);
extern void __tsan_switch_to_fiber(void *fiber, unsigned flags);
static AEGIR_RT_THREAD_LOCAL void *rt_current_worker_fiber = NULL;
#endif

static void rt_task_wake(RtTask *task, bool force);
static void rt_task_park_current(bool cancel_wake, bool has_deadline,
                                 uint64_t deadline_ms);
static bool rt_task_timer_cancel(RtTask *task);
static uint64_t rt_current_owner_id(void);

static void rt_waitnode_push(RtWaitNode *node, RtWaitNode **head) {
    node->task = rt_task_self();
    node->woken = false;
    node->next = *head;
    *head = node;
}

static bool rt_waitnode_remove(RtWaitNode *node, RtWaitNode **head) {
    RtWaitNode **pp = head;
    while (*pp != NULL) {
        if (*pp == node) {
            *pp = node->next;
            node->next = NULL;
            return true;
        }
        pp = &(*pp)->next;
    }
    return false;
}

static void rt_wake_one_list_locked(RtWaitNode **head) {
    RtWaitNode *node = *head;
    if (node == NULL) {
        return;
    }
    *head = node->next;
    node->next = NULL;
    node->woken = true;
    rt_task_wake(node->task, true);
}

static void rt_wake_all_list_locked(RtWaitNode **head) {
    RtWaitNode *node = *head;
    *head = NULL;
    while (node != NULL) {
        RtWaitNode *next = node->next;
        node->next = NULL;
        node->woken = true;
        rt_task_wake(node->task, true);
        node = next;
    }
}

typedef struct RtNode {
    struct RtNode *next;
    void *ptr;
} RtNode;

static pthread_mutex_t rt_reg_mu = PTHREAD_MUTEX_INITIALIZER;
static RtNode *rt_registry = NULL;

/* Keep runtime objects reachable from a static root until process exit. Freeing
 * shared handles is impossible without destructors; leaked-but-reachable
 * objects are intentional and bounded by explicit program operations. */
static void *rt_register(void *ptr) {
    RtNode *n;
    if (ptr == NULL) {
        return NULL;
    }
    n = (RtNode *)malloc(sizeof(RtNode));
    if (n == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    n->ptr = ptr;
    (void)pthread_mutex_lock(&rt_reg_mu);
    n->next = rt_registry;
    rt_registry = n;
    (void)pthread_mutex_unlock(&rt_reg_mu);
    return ptr;
}

/* Global select wakeup condition. Channel state changes increment the
 * generation under rt_sel_mu and broadcast rt_sel_cond. Selectors snapshot the
 * generation before scanning channels and re-check it before waiting, so no
 * wakeup can be lost between the scan and the wait. */
static pthread_mutex_t rt_sel_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t rt_sel_cond = PTHREAD_COND_INITIALIZER;
static uint64_t rt_sel_gen = 0;
static _Atomic uint64_t rt_sel_cursor = 0;
static RtWaitNode *rt_sel_wait_tasks = NULL;

static void rt_sel_notify(void) {
    (void)pthread_mutex_lock(&rt_sel_mu);
    rt_sel_gen++;
    (void)pthread_cond_broadcast(&rt_sel_cond);
    rt_wake_all_list_locked(&rt_sel_wait_tasks);
    (void)pthread_mutex_unlock(&rt_sel_mu);
}

typedef struct RtChanNode {
    struct RtChanNode *next;
    uint8_t data[];
} RtChanNode;

struct RtChan {
    pthread_mutex_t mu;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    bool closed;
    bool bounded;
    size_t cap;
    size_t elem_size;
    size_t head;
    size_t count;
    uint8_t *ring;
    RtChanNode *first;
    RtChanNode *last;
    RtWaitNode *wait_empty_tasks;
    RtWaitNode *wait_full_tasks;
};

static void rt_chan_copy_in(uint8_t *dst, const void *src, size_t n) {
    if (n > 0 && src == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null channel payload");
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
}

static bool rt_size_mul_checked(size_t a, size_t b, size_t *out) {
    if (a != 0 && b > SIZE_MAX / a) {
        return false;
    }
    *out = a * b;
    return true;
}

RtChan *rt_chan_create_typed(int32_t capacity, uint32_t elem_size) {
    RtChan *c;
    size_t esize = elem_size == 0u ? 1u : (size_t)elem_size;
    if (esize > 1048576u) {
        rt_trap_detail(RT_TRAP_R0000, "channel element size out of range");
    }
    c = (RtChan *)calloc(1, sizeof(RtChan));
    if (c == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    if (pthread_mutex_init(&c->mu, NULL) != 0 ||
        pthread_cond_init(&c->not_empty, NULL) != 0 ||
        pthread_cond_init(&c->not_full, NULL) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "channel init failed");
    }
    c->closed = false;
    c->elem_size = esize;
    if (capacity > 0) {
        size_t cap = (size_t)capacity;
        size_t bytes = 0;
        c->bounded = true;
        c->cap = cap;
        if (!rt_size_mul_checked(cap, esize, &bytes)) {
            rt_trap_detail(RT_TRAP_R0000, "channel buffer size overflow");
        }
        c->ring = (uint8_t *)calloc(1, bytes == 0 ? 1u : bytes);
        if (c->ring == NULL) {
            rt_trap_detail(RT_TRAP_R0000, "out of memory");
        }
    } else {
        c->bounded = false;
    }
    return (RtChan *)rt_register(c);
}

RtChan *rt_chan_create(int32_t capacity) {
    return rt_chan_create_typed(capacity, (uint32_t)sizeof(int64_t));
}

static bool rt_chan_try_send_locked(RtChan *c, const void *value) {
    if (c->closed) {
        return false;
    }
    if (c->bounded) {
        size_t off;
        if (c->count == c->cap) {
            return false;
        }
        off = ((c->head + c->count) % c->cap) * c->elem_size;
        rt_chan_copy_in(c->ring + off, value, c->elem_size);
        c->count++;
    } else {
        RtChanNode *node;
        size_t total = 0;
        if (!rt_size_mul_checked(1u, c->elem_size, &total) ||
            total > SIZE_MAX - sizeof(RtChanNode)) {
            rt_trap_detail(RT_TRAP_R0000, "channel node size overflow");
        }
        node = (RtChanNode *)malloc(sizeof(RtChanNode) + c->elem_size);
        if (node == NULL) {
            rt_trap_detail(RT_TRAP_R0000, "out of memory");
        }
        node->next = NULL;
        rt_chan_copy_in(node->data, value, c->elem_size);
        if (c->last == NULL) {
            c->first = node;
            c->last = node;
        } else {
            c->last->next = node;
            c->last = node;
        }
        c->count++;
    }
    (void)pthread_cond_signal(&c->not_empty);
    rt_wake_one_list_locked(&c->wait_empty_tasks);
    return true;
}

static void rt_chan_reclaim_ring_locked(RtChan *c) {
    if (c->closed && c->count == 0 && c->ring != NULL) {
        free(c->ring);
        c->ring = NULL;
        c->cap = 0;
        c->head = 0;
    }
}

static void rt_chan_pop_locked(RtChan *c, void *out) {
    if (c->bounded) {
        size_t off = c->head * c->elem_size;
        if (out != NULL && c->elem_size > 0) {
            memcpy(out, c->ring + off, c->elem_size);
        }
        c->head = (c->head + 1u) % c->cap;
    } else {
        RtChanNode *node = c->first;
        if (out != NULL && c->elem_size > 0) {
            memcpy(out, node->data, c->elem_size);
        }
        c->first = node->next;
        if (c->first == NULL) {
            c->last = NULL;
        }
        free(node);
    }
    c->count--;
    if (c->bounded) {
        (void)pthread_cond_signal(&c->not_full);
        rt_wake_one_list_locked(&c->wait_full_tasks);
    }
    rt_chan_reclaim_ring_locked(c);
}

bool rt_chan_send_bytes(RtChan *c, const void *value) {
    bool ok;
    if (c == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null channel");
    }
    (void)pthread_mutex_lock(&c->mu);
    if (c->closed) {
        (void)pthread_mutex_unlock(&c->mu);
        return false;
    }
    if (c->bounded) {
        while (c->count == c->cap && !c->closed) {
            if (rt_task_self() != NULL) {
                RtWaitNode node;
                rt_waitnode_push(&node, &c->wait_full_tasks);
                (void)pthread_mutex_unlock(&c->mu);
                rt_task_park_current(false, false, 0);
                (void)pthread_mutex_lock(&c->mu);
                if (!node.woken) {
                    (void)rt_waitnode_remove(&node, &c->wait_full_tasks);
                }
            } else {
                (void)pthread_cond_wait(&c->not_full, &c->mu);
            }
        }
        if (c->closed) {
            (void)pthread_mutex_unlock(&c->mu);
            return false;
        }
    }
    ok = rt_chan_try_send_locked(c, value);
    (void)pthread_mutex_unlock(&c->mu);
    if (ok) {
        rt_sel_notify();
    }
    return ok;
}

bool rt_chan_try_send_bytes(RtChan *c, const void *value) {
    bool ok;
    if (c == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null channel");
    }
    (void)pthread_mutex_lock(&c->mu);
    ok = rt_chan_try_send_locked(c, value);
    (void)pthread_mutex_unlock(&c->mu);
    if (ok) {
        rt_sel_notify();
    }
    return ok;
}

bool rt_chan_send(RtChan *c, int64_t value) {
    return rt_chan_send_bytes(c, &value);
}

bool rt_chan_recv_bytes(RtChan *c, void *out) {
    bool ok;
    if (c == NULL || out == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null channel receive");
    }
    (void)pthread_mutex_lock(&c->mu);
    while (c->count == 0 && !c->closed) {
        if (rt_task_self() != NULL) {
            RtWaitNode node;
            rt_waitnode_push(&node, &c->wait_empty_tasks);
            (void)pthread_mutex_unlock(&c->mu);
            rt_task_park_current(false, false, 0);
            (void)pthread_mutex_lock(&c->mu);
            if (!node.woken) {
                (void)rt_waitnode_remove(&node, &c->wait_empty_tasks);
            }
        } else {
            (void)pthread_cond_wait(&c->not_empty, &c->mu);
        }
    }
    if (c->count == 0) {
        bool closed = c->closed;
        rt_chan_reclaim_ring_locked(c);
        (void)pthread_mutex_unlock(&c->mu);
        if (closed) {
            return false;
        }
        rt_trap_detail(RT_TRAP_R0000, "channel state corrupt");
    }
    rt_chan_pop_locked(c, out);
    ok = true;
    (void)pthread_mutex_unlock(&c->mu);
    rt_sel_notify();
    return ok;
}

bool rt_chan_try_recv_bytes(RtChan *c, void *out) {
    bool ok = false;
    if (c == NULL || out == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null channel receive");
    }
    (void)pthread_mutex_lock(&c->mu);
    if (c->count > 0) {
        rt_chan_pop_locked(c, out);
        ok = true;
    } else {
        rt_chan_reclaim_ring_locked(c);
    }
    (void)pthread_mutex_unlock(&c->mu);
    if (ok) {
        rt_sel_notify();
    }
    return ok;
}

bool rt_chan_recv(RtChan *c, int64_t *out) {
    return rt_chan_recv_bytes(c, (void *)out);
}

bool rt_chan_is_closed(RtChan *c) {
    bool closed;
    if (c == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null channel");
    }
    (void)pthread_mutex_lock(&c->mu);
    closed = c->closed;
    (void)pthread_mutex_unlock(&c->mu);
    return closed;
}

void rt_chan_close(RtChan *c) {
    if (c == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&c->mu);
    c->closed = true;
    rt_chan_reclaim_ring_locked(c);
    (void)pthread_cond_broadcast(&c->not_empty);
    (void)pthread_cond_broadcast(&c->not_full);
    rt_wake_all_list_locked(&c->wait_empty_tasks);
    rt_wake_all_list_locked(&c->wait_full_tasks);
    (void)pthread_mutex_unlock(&c->mu);
    rt_sel_notify();
}

/* Select arm kinds mirror SelectArmKind in ast.h. */
typedef struct RtSelectArm {
    int kind; /* 0 recv, 1 send, 2 closed, 3 default */
    RtChan *chan;
    uint8_t *send_value;
    void *recv_out;
} RtSelectArm;

typedef struct RtSelectCtx {
    RtSelectArm *arms;
    size_t n;
    size_t cap;
    struct RtSelectCtx *prev;
} RtSelectCtx;

#define RT_SELECT_MAX_DEPTH 64u

static RT_NOINLINE void rt_select_leave(RtSelectCtx *ctx) {
    rt_select_top = ctx->prev;
    rt_select_depth--;
}

static RtSelectArm *rt_select_append_arm(int kind) {
    RtSelectCtx *ctx = rt_select_top;
    RtSelectArm *arm;
    if (ctx == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "select arm outside select");
    }
    if (ctx->n == ctx->cap) {
        size_t new_cap = ctx->cap == 0 ? 4u : ctx->cap * 2u;
        RtSelectArm *tmp;
        if (new_cap > SIZE_MAX / sizeof(RtSelectArm)) {
            rt_trap_detail(RT_TRAP_R0000, "select arm overflow");
        }
        tmp = (RtSelectArm *)realloc(ctx->arms,
                                     new_cap * sizeof(RtSelectArm));
        if (tmp == NULL) {
            rt_trap_detail(RT_TRAP_R0000, "out of memory");
        }
        ctx->arms = tmp;
        ctx->cap = new_cap;
    }
    arm = &ctx->arms[ctx->n++];
    memset(arm, 0, sizeof(*arm));
    arm->kind = kind;
    return arm;
}

void rt_select_begin(void) {
    RtSelectCtx *ctx;
    if (rt_select_depth >= RT_SELECT_MAX_DEPTH) {
        rt_trap_detail(RT_TRAP_R0000, "select nesting overflow");
    }
    ctx = (RtSelectCtx *)calloc(1, sizeof(RtSelectCtx));
    if (ctx == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    ctx->prev = rt_select_top;
    rt_select_top = ctx;
    rt_select_depth++;
}

void rt_select_add_recv(RtChan *c, void *out) {
    RtSelectArm *arm;
    if (c == NULL || out == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null select receive");
    }
    arm = rt_select_append_arm(0);
    arm->chan = c;
    arm->recv_out = out;
}

void rt_select_add_send(RtChan *c, const void *value) {
    RtSelectArm *arm;
    uint8_t *copy;
    if (c == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null select send channel");
    }
    arm = rt_select_append_arm(1);
    arm->chan = c;
    copy = (uint8_t *)malloc(c->elem_size == 0 ? 1u : c->elem_size);
    if (copy == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    rt_chan_copy_in(copy, value, c->elem_size);
    arm->send_value = copy;
}

void rt_select_add_closed(RtChan *c) {
    RtSelectArm *arm;
    if (c == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null select closed channel");
    }
    arm = rt_select_append_arm(2);
    arm->chan = c;
}

void rt_select_add_default(void) {
    (void)rt_select_append_arm(3);
}

static void rt_select_free_ctx(RtSelectCtx *ctx) {
    size_t i;
    if (ctx == NULL) {
        return;
    }
    for (i = 0; i < ctx->n; i++) {
        free(ctx->arms[i].send_value);
    }
    free(ctx->arms);
    free(ctx);
}

static bool rt_select_arm_ready_lock(RtChan *c, int kind) {
    bool ready = false;
    (void)pthread_mutex_lock(&c->mu);
    if (kind == 0) {
        ready = c->count > 0;
    } else if (kind == 1) {
        ready = !c->closed && (!c->bounded || c->count < c->cap);
    } else if (kind == 2) {
        ready = c->closed;
    }
    (void)pthread_mutex_unlock(&c->mu);
    return ready;
}

static bool rt_select_try_arm(RtSelectArm *arm) {
    RtChan *c = arm->chan;
    bool done = false;
    (void)pthread_mutex_lock(&c->mu);
    if (arm->kind == 0) {
        if (c->count > 0) {
            rt_chan_pop_locked(c, arm->recv_out);
            done = true;
        }
    } else if (arm->kind == 1) {
        if (!c->closed && (!c->bounded || c->count < c->cap)) {
            done = rt_chan_try_send_locked(c, arm->send_value);
        }
    } else if (arm->kind == 2) {
        done = c->closed;
    }
    (void)pthread_mutex_unlock(&c->mu);
    return done;
}

int64_t rt_select_run(void) {
    RtSelectCtx *ctx = rt_select_top;
    size_t i;
    size_t nondefault = 0;
    size_t start = 0;
    int64_t selected = -1;
    if (ctx == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "select_run without select_begin");
    }
    if (ctx->n == 0) {
        rt_trap_detail(RT_TRAP_R0000, "empty select");
    }
    for (i = 0; i < ctx->n; i++) {
        if (ctx->arms[i].kind != 3) {
            nondefault++;
        }
    }
    if (nondefault > 0) {
        start = (size_t)(atomic_fetch_add_explicit(
                             &rt_sel_cursor, 1u, memory_order_relaxed) %
                         (uint64_t)nondefault);
    }
    for (;;) {
        uint64_t gen;
        size_t k;
        (void)pthread_mutex_lock(&rt_sel_mu);
        gen = rt_sel_gen;
        (void)pthread_mutex_unlock(&rt_sel_mu);
        for (k = 0; k < nondefault; k++) {
            size_t want = (start + k) % nondefault;
            size_t ord = 0;
            size_t j;
            for (j = 0; j < ctx->n; j++) {
                if (ctx->arms[j].kind == 3) {
                    continue;
                }
                if (ord == want) {
                    RtSelectArm *arm = &ctx->arms[j];
                    if (rt_select_arm_ready_lock(arm->chan, arm->kind) &&
                        rt_select_try_arm(arm)) {
                        selected = (int64_t)j;
                    }
                    break;
                }
                ord++;
            }
            if (selected >= 0) {
                break;
            }
        }
        if (selected >= 0) {
            break;
        }
        for (i = 0; i < ctx->n; i++) {
            if (ctx->arms[i].kind == 3) {
                selected = (int64_t)i;
                break;
            }
        }
        if (selected >= 0) {
            break;
        }
        (void)pthread_mutex_lock(&rt_sel_mu);
        if (rt_sel_gen == gen) {
            if (rt_task_self() != NULL) {
                RtWaitNode node;
                rt_waitnode_push(&node, &rt_sel_wait_tasks);
                (void)pthread_mutex_unlock(&rt_sel_mu);
                rt_task_park_current(false, false, 0);
                (void)pthread_mutex_lock(&rt_sel_mu);
                if (!node.woken) {
                    (void)rt_waitnode_remove(&node, &rt_sel_wait_tasks);
                }
            } else {
                (void)pthread_cond_wait(&rt_sel_cond, &rt_sel_mu);
            }
        }
        (void)pthread_mutex_unlock(&rt_sel_mu);
    }
    rt_select_leave(ctx); /* arms may have parked this task */
    rt_select_free_ctx(ctx);
    rt_sel_notify();
    return selected;
}

struct RtMutex {
    pthread_mutex_t state_mu;
    pthread_cond_t cond;
    uint64_t owner_id;
    bool owned;
    bool has_payload;
    size_t payload_size;
    uint8_t *payload;
    RtWaitNode *wait_tasks;
};

static RtMutex *rt_mutex_alloc(void) {
    RtMutex *m = (RtMutex *)calloc(1, sizeof(RtMutex));
    if (m == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    if (pthread_mutex_init(&m->state_mu, NULL) != 0 ||
        pthread_cond_init(&m->cond, NULL) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "mutex init failed");
    }
    return m;
}

RtMutex *rt_mutex_create(void) {
    return (RtMutex *)rt_register(rt_mutex_alloc());
}

RtMutex *rt_mutex_create_payload(size_t size, const void *initial) {
    RtMutex *m = rt_mutex_alloc();
    if (size == 0 || size > 1048576u) {
        rt_trap_detail(RT_TRAP_R0000, "mutex payload size out of range");
    }
    m->payload = (uint8_t *)calloc(1, size);
    if (m->payload == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    m->payload_size = size;
    m->has_payload = true;
    if (initial != NULL) {
        memcpy(m->payload, initial, size);
    }
    return (RtMutex *)rt_register(m);
}

void rt_mutex_lock(RtMutex *m) {
    uint64_t self;
    if (m == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null mutex");
    }
    self = rt_current_owner_id();
    if (pthread_mutex_lock(&m->state_mu) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "mutex lock failed");
    }
    while (m->owned) {
        if (rt_task_self() != NULL) {
            RtWaitNode node;
            rt_waitnode_push(&node, &m->wait_tasks);
            (void)pthread_mutex_unlock(&m->state_mu);
            rt_task_park_current(false, false, 0);
            if (pthread_mutex_lock(&m->state_mu) != 0) {
                rt_trap_detail(RT_TRAP_R0000, "mutex lock failed");
            }
            if (!node.woken) {
                (void)rt_waitnode_remove(&node, &m->wait_tasks);
            }
        } else {
            (void)pthread_cond_wait(&m->cond, &m->state_mu);
        }
    }
    m->owner_id = self;
    m->owned = true;
    (void)pthread_mutex_unlock(&m->state_mu);
}

void rt_mutex_unlock(RtMutex *m) {
    if (m == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null mutex");
    }
    (void)pthread_mutex_lock(&m->state_mu);
    m->owned = false;
    m->owner_id = 0;
    rt_wake_one_list_locked(&m->wait_tasks);
    (void)pthread_cond_signal(&m->cond);
    (void)pthread_mutex_unlock(&m->state_mu);
}

static pthread_mutex_t rt_global_mu = PTHREAD_MUTEX_INITIALIZER;

void rt_global_lock(void) {
    if (pthread_mutex_lock(&rt_global_mu) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "global lock failed");
    }
}

void rt_global_unlock(void) {
    if (pthread_mutex_unlock(&rt_global_mu) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "global unlock failed");
    }
}

float rt_atomic_load_f32(const float *ptr) {
    uint32_t bits = 0;
    float value;
    if (ptr == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null float global");
    }
    __atomic_load((const uint32_t *)(const void *)ptr, &bits,
                  __ATOMIC_SEQ_CST);
    memcpy(&value, &bits, sizeof(value));
    return value;
}

void rt_atomic_store_f32(float *ptr, float value) {
    uint32_t bits;
    if (ptr == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null float global");
    }
    memcpy(&bits, &value, sizeof(bits));
    __atomic_store((uint32_t *)(void *)ptr, &bits, __ATOMIC_SEQ_CST);
}

double rt_atomic_load_f64(const double *ptr) {
    uint64_t bits = 0;
    double value;
    if (ptr == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null float global");
    }
    __atomic_load((const uint64_t *)(const void *)ptr, &bits,
                  __ATOMIC_SEQ_CST);
    memcpy(&value, &bits, sizeof(value));
    return value;
}

void rt_atomic_store_f64(double *ptr, double value) {
    uint64_t bits;
    if (ptr == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null float global");
    }
    memcpy(&bits, &value, sizeof(bits));
    __atomic_store((uint64_t *)(void *)ptr, &bits, __ATOMIC_SEQ_CST);
}

static bool rt_mutex_enter_payload(RtMutex *m) {
    bool self;
    uint64_t cur = rt_current_owner_id();
    (void)pthread_mutex_lock(&m->state_mu);
    self = m->owned && m->owner_id == cur;
    (void)pthread_mutex_unlock(&m->state_mu);
    if (!self) {
        rt_mutex_lock(m);
    }
    return !self;
}

static void rt_mutex_leave_payload(RtMutex *m, bool acquired) {
    if (acquired) {
        rt_mutex_unlock(m);
    }
}

void rt_mutex_get(RtMutex *m, void *out) {
    bool acquired;
    if (m == NULL || out == NULL || !m->has_payload) {
        rt_trap_detail(RT_TRAP_R0000, "invalid mutex payload access");
    }
    acquired = rt_mutex_enter_payload(m);
    memcpy(out, m->payload, m->payload_size);
    rt_mutex_leave_payload(m, acquired);
}

void rt_mutex_swap(RtMutex *m, const void *in, void *out) {
    bool acquired;
    if (m == NULL || in == NULL || !m->has_payload) {
        rt_trap_detail(RT_TRAP_R0000, "invalid mutex payload access");
    }
    acquired = rt_mutex_enter_payload(m);
    if (out != NULL) {
        memcpy(out, m->payload, m->payload_size);
    }
    memcpy(m->payload, in, m->payload_size);
    rt_mutex_leave_payload(m, acquired);
}

/* Atomic ordering codes: 0 relaxed, 1 acquire, 2 release, 3 acq_rel,
 * 4 seq_cst. */
static uint64_t rt_atomic_mask(uint32_t width) {
    if (width == 8u) {
        return UINT64_C(0xFF);
    }
    if (width == 32u) {
        return UINT64_C(0xFFFFFFFF);
    }
    return UINT64_MAX;
}

static uint64_t rt_atomic_raw_load(RtAtomic *a, int order) {
    if (a->width == 64u) {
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
        return (uint64_t)v & rt_atomic_mask(a->width);
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic load ordering");
}

static void rt_atomic_raw_store(RtAtomic *a, uint64_t bits, int order) {
    bits &= rt_atomic_mask(a->width);
    if (a->width == 64u) {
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

static uint64_t rt_atomic_raw_add(RtAtomic *a, uint64_t delta, int order) {
    uint64_t mask = rt_atomic_mask(a->width);
    delta &= mask;
    if (a->width == 64u) {
        switch (order) {
        case 0: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_relaxed);
        case 1: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_acquire);
        case 2: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_release);
        case 3: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_acq_rel);
        case 4: return (uint64_t)atomic_fetch_add_explicit(&a->v64, delta, memory_order_seq_cst);
        default: break;
        }
    } else if (a->width == 32u) {
        uint32_t d = (uint32_t)delta;
        switch (order) {
        case 0: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_relaxed);
        case 1: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_acquire);
        case 2: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_release);
        case 3: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_acq_rel);
        case 4: return (uint64_t)atomic_fetch_add_explicit(&a->v32, d, memory_order_seq_cst);
        default: break;
        }
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic add");
}

static uint64_t rt_atomic_raw_cas(RtAtomic *a, uint64_t expected,
                                  uint64_t desired, int order) {
    uint64_t mask = rt_atomic_mask(a->width);
    expected &= mask;
    desired &= mask;
    if (a->width == 64u) {
        uint64_t exp = expected;
        switch (order) {
        case 0:
            (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_relaxed,
                                              memory_order_relaxed);
            return exp;
        case 1:
            (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_acquire,
                                              memory_order_acquire);
            return exp;
        case 2:
            (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_release,
                                              memory_order_relaxed);
            return exp;
        case 3:
            (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_acq_rel,
                                              memory_order_acquire);
            return exp;
        case 4:
            (void)atomic_compare_exchange_strong_explicit(&a->v64, &exp, desired, memory_order_seq_cst,
                                              memory_order_seq_cst);
            return exp;
        default: break;
        }
    } else {
        uint32_t exp = (uint32_t)expected;
        uint32_t des = (uint32_t)desired;
        switch (order) {
        case 0:
            (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_relaxed,
                                              memory_order_relaxed);
            return (uint64_t)exp & mask;
        case 1:
            (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_acquire,
                                              memory_order_acquire);
            return (uint64_t)exp & mask;
        case 2:
            (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_release,
                                              memory_order_relaxed);
            return (uint64_t)exp & mask;
        case 3:
            (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_acq_rel,
                                              memory_order_acquire);
            return (uint64_t)exp & mask;
        case 4:
            (void)atomic_compare_exchange_strong_explicit(&a->v32, &exp, des, memory_order_seq_cst,
                                              memory_order_seq_cst);
            return (uint64_t)exp & mask;
        default: break;
        }
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic cas");
}

RtAtomic *rt_atomic_create_typed(uint64_t initial_bits, uint32_t width) {
    RtAtomic *a;
    if (width != 8u && width != 32u && width != 64u) {
        rt_trap_detail(RT_TRAP_R0000, "invalid atomic width");
    }
    a = (RtAtomic *)calloc(1, sizeof(RtAtomic));
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    a->width = width;
    if (pthread_mutex_init(&a->wmu, NULL) != 0 ||
        pthread_cond_init(&a->wcond, NULL) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "atomic wait init failed");
    }
    if (width == 64u) {
        atomic_store_explicit(&a->v64, initial_bits, memory_order_seq_cst);
    } else {
        atomic_store_explicit(&a->v32,
                         (uint32_t)(initial_bits & rt_atomic_mask(width)),
                         memory_order_seq_cst);
    }
    return (RtAtomic *)rt_register(a);
}

RtAtomic *rt_atomic_create(int64_t initial) {
    uint64_t bits;
    memcpy(&bits, &initial, sizeof(bits));
    return rt_atomic_create_typed(bits, 64u);
}

uint64_t rt_atomic_load_ord(RtAtomic *a, int32_t order) {
    if (a == NULL || order < 0 || order > 4) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic load");
    }
    return rt_atomic_raw_load(a, (int)order) & rt_atomic_mask(a->width);
}

void rt_atomic_store_ord(RtAtomic *a, uint64_t bits, int32_t order) {
    if (a == NULL || order < 0 || order > 4) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic store");
    }
    rt_atomic_raw_store(a, bits, (int)order);
}

uint64_t rt_atomic_add_ord(RtAtomic *a, uint64_t delta, int32_t order) {
    if (a == NULL || order < 0 || order > 4) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic add");
    }
    return rt_atomic_raw_add(a, delta, (int)order) & rt_atomic_mask(a->width);
}

uint64_t rt_atomic_cas_ord(RtAtomic *a, uint64_t expected, uint64_t desired,
                           int32_t order) {
    if (a == NULL || order < 0 || order > 4) {
        rt_trap_detail(RT_TRAP_R0000, "null or invalid atomic cas");
    }
    return rt_atomic_raw_cas(a, expected, desired, (int)order) &
           rt_atomic_mask(a->width);
}

void rt_atomic_fence_ord(int32_t order) {
    switch (order) {
    case 1: atomic_thread_fence(memory_order_acquire); return;
    case 2: atomic_thread_fence(memory_order_release); return;
    case 3: atomic_thread_fence(memory_order_acq_rel); return;
    case 4: atomic_thread_fence(memory_order_seq_cst); return;
    default: break;
    }
    rt_trap_detail(RT_TRAP_R0000, "invalid atomic fence ordering");
}

int64_t rt_atomic_load(RtAtomic *a) {
    uint64_t bits = rt_atomic_load_ord(a, 4);
    int64_t v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

void rt_atomic_store(RtAtomic *a, int64_t value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    rt_atomic_store_ord(a, bits, 4);
}

int64_t rt_atomic_add(RtAtomic *a, int64_t delta) {
    uint64_t dbits;
    uint64_t prev;
    int64_t v;
    memcpy(&dbits, &delta, sizeof(dbits));
    prev = rt_atomic_add_ord(a, dbits, 4);
    memcpy(&v, &prev, sizeof(v));
    return v;
}

int64_t rt_atomic_cas(RtAtomic *a, int64_t expected, int64_t desired) {
    uint64_t eb;
    uint64_t db;
    uint64_t prev;
    int64_t v;
    memcpy(&eb, &expected, sizeof(eb));
    memcpy(&db, &desired, sizeof(db));
    prev = rt_atomic_cas_ord(a, eb, db, 4);
    memcpy(&v, &prev, sizeof(v));
    return v;
}

bool rt_atomic_wait(RtAtomic *a, uint64_t expected, int64_t timeout_ms) {
    uint64_t mask;
    uint64_t gen;
    struct timespec deadline;
    bool has_deadline = false;
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null atomic wait");
    }
    mask = rt_atomic_mask(a->width);
    expected &= mask;
    if (rt_task_self() != NULL) {
        int64_t mono_deadline = 0;
        int64_t now;
        if (timeout_ms > 0) {
            now = rt_clock_now_ms();
            mono_deadline = now > INT64_MAX - timeout_ms
                                ? INT64_MAX : now + timeout_ms;
        }
        (void)pthread_mutex_lock(&a->wmu);
        gen = a->wake_gen;
        for (;;) {
            if ((rt_atomic_raw_load(a, 1) & mask) != expected) {
                (void)pthread_mutex_unlock(&a->wmu);
                return true;
            }
            if (timeout_ms == 0) {
                (void)pthread_mutex_unlock(&a->wmu);
                return false;
            }
            if (a->wake_gen != gen) {
                (void)pthread_mutex_unlock(&a->wmu);
                return true;
            }
            if (timeout_ms > 0 && rt_clock_now_ms() >= mono_deadline) {
                (void)pthread_mutex_unlock(&a->wmu);
                return false;
            }
            {
                RtWaitNode node;
                rt_waitnode_push(&node, &a->wait_tasks);
                (void)pthread_mutex_unlock(&a->wmu);
                rt_task_park_current(false, timeout_ms > 0, (uint64_t)mono_deadline);
                (void)pthread_mutex_lock(&a->wmu);
                if (!node.woken) {
                    (void)rt_waitnode_remove(&node, &a->wait_tasks);
                }
            }
        }
    }
    if (timeout_ms > 0) {
        if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) {
            rt_trap_detail(RT_TRAP_R0000, "clock_gettime failed");
        }
        {
            int64_t sec = timeout_ms / 1000;
            int64_t nsec = (timeout_ms % 1000) * 1000000;
            deadline.tv_sec += (time_t)sec;
            deadline.tv_nsec += (long)nsec;
            if (deadline.tv_nsec >= 1000000000L) {
                deadline.tv_sec += 1;
                deadline.tv_nsec -= 1000000000L;
            }
        }
        has_deadline = true;
    }
    (void)pthread_mutex_lock(&a->wmu);
    gen = a->wake_gen;
    for (;;) {
        if ((rt_atomic_raw_load(a, 1) & mask) != expected) {
            (void)pthread_mutex_unlock(&a->wmu);
            return true;
        }
        if (timeout_ms == 0) {
            (void)pthread_mutex_unlock(&a->wmu);
            return false;
        }
        if (a->wake_gen != gen) {
            (void)pthread_mutex_unlock(&a->wmu);
            return true;
        }
        if (has_deadline) {
            int rc = pthread_cond_timedwait(&a->wcond, &a->wmu, &deadline);
            if (rc == ETIMEDOUT) {
                (void)pthread_mutex_unlock(&a->wmu);
                return false;
            }
        } else {
            (void)pthread_cond_wait(&a->wcond, &a->wmu);
        }
        if (a->wake_gen != gen) {
            (void)pthread_mutex_unlock(&a->wmu);
            return true;
        }
    }
}

void rt_atomic_wake_one(RtAtomic *a) {
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null atomic wake");
    }
    (void)pthread_mutex_lock(&a->wmu);
    a->wake_gen++;
    (void)pthread_cond_signal(&a->wcond);
    rt_wake_one_list_locked(&a->wait_tasks);
    (void)pthread_mutex_unlock(&a->wmu);
}

void rt_atomic_wake_all(RtAtomic *a) {
    if (a == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null atomic wake");
    }
    (void)pthread_mutex_lock(&a->wmu);
    a->wake_gen++;
    (void)pthread_cond_broadcast(&a->wcond);
    rt_wake_all_list_locked(&a->wait_tasks);
    (void)pthread_mutex_unlock(&a->wmu);
}

/* Threads, async tasks, and the stackful work-stealing M:N executor. */
typedef struct RtThread RtThread;

struct RtThread {
    pthread_mutex_t mu;
    pthread_cond_t done_cv;
    pthread_t tid;
    rt_thread_entry entry;
    void *arg;
    bool joined;
    bool detached;
    bool consumed;
    bool scoped;
    bool started;
    bool is_task;
    bool done;
    bool has_exc;
    RtException exc;
    RtExcFrame exc_frames[RT_EXC_MAX_FRAMES];
    uint32_t exc_nframes;
    uint32_t exc_total_frames;
    _Atomic bool cancel_requested;
    _Atomic int state; /* 0 pending, 1 running, 2 done, 3 cancelled */
    RtWaitNode *wait_tasks;
    RtTask *task;
};

#define RT_TASK_MAX_WORKERS 64
#define RT_TASK_STACK_SIZE (512u * 1024u)
#define RT_TIMER_WHEEL 256u
#define RT_TASK_RUNNING 1
#define RT_TASK_WAITING 2
#define RT_TASK_READY 3

/* Thread-local language state that belongs to a task, not to the worker that
 * happens to run it. Held here while the task is switched out. */
typedef struct RtTaskLocals {
    RtException exc;
    bool exc_pending;
    uint32_t exc_nframes;
    uint32_t exc_total_frames;
    RtExcFrame exc_frames[RT_EXC_MAX_FRAMES];
    struct RtSelectCtx *select_top;
    uint32_t select_depth;
    struct RtScopeFrame *scope_top;
    uint32_t scope_depth;
    uint32_t call_depth;
    uint32_t frames_cap;
    RtTrapFrame *frames;
} RtTaskLocals;

struct RtTask {
    RtTaskLocals locals;
    rt_thread_entry entry;
    void *arg;
    RtThread *handle;
    ucontext_t ctx;
    uint8_t *stack;
    void *tsan_fiber;
#if defined(AEGIR_CONFIG_ASAN)
    void *asan_fake_stack;
    const void *asan_worker_stack; /* stack of the worker running this task */
    size_t asan_worker_stack_size;
#endif
    pthread_mutex_t mu;
    _Atomic int state;
    _Atomic bool cancel_requested;
    uint64_t id;
    bool fresh;
    bool finished;
    bool yielded;
    _Atomic bool parked;
    bool wake_pending;
    bool cancel_wake;
    bool queued;
    bool resume_flag;
    int home_worker;
    /* Timer wheel entry. */
    bool timer_active;
    int64_t deadline_ms;
    int tw_bucket;
    RtTask *tw_next;
    RtTask **tw_pprev;
    /* Per-worker run-queue links. */
    RtTask *next;
    RtTask *qprev;
};

typedef struct RtWorkerQueue {
    RtTask *head;
    RtTask *tail;
} RtWorkerQueue;

static pthread_mutex_t rt_pool_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t rt_pool_cv = PTHREAD_COND_INITIALIZER;
static RtWorkerQueue rt_pool_q[RT_TASK_MAX_WORKERS];
static int rt_pool_desired = 1;
static int rt_pool_started = 0;
static uint64_t rt_task_next_id = 1;
static uint64_t rt_pool_rr = 0;
static RtTask *rt_timer_buckets[RT_TIMER_WHEEL];

static uint64_t rt_current_owner_id(void) {
    if (rt_task_self() != NULL) {
        return UINT64_C(0x8000000000000000) | rt_task_self()->id;
    }
    return ((uint64_t)(uintptr_t)pthread_self()) & UINT64_C(0x7FFFFFFFFFFFFFFF);
}

static void rt_cond_timedwait_ms(pthread_cond_t *cv, pthread_mutex_t *mu,
                                 int64_t delay_ms) {
    struct timespec ts;
    int64_t sec;
    int64_t nsec;
    if (delay_ms < 0) {
        delay_ms = 0;
    }
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return;
    }
    sec = delay_ms / 1000;
    nsec = (delay_ms % 1000) * 1000000;
    ts.tv_sec += (time_t)sec;
    ts.tv_nsec += (long)nsec;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(cv, mu, &ts);
}

static void rt_timer_remove_locked(RtTask *tk) {
    if (!tk->timer_active) {
        return;
    }
    *tk->tw_pprev = tk->tw_next;
    if (tk->tw_next != NULL) {
        tk->tw_next->tw_pprev = tk->tw_pprev;
    }
    tk->tw_next = NULL;
    tk->tw_pprev = NULL;
    tk->timer_active = false;
}

static void rt_timer_add_locked(RtTask *tk, int64_t deadline_ms) {
    int b;
    if (tk->timer_active) {
        rt_timer_remove_locked(tk);
    }
    b = (int)((uint64_t)deadline_ms % (uint64_t)RT_TIMER_WHEEL);
    tk->deadline_ms = deadline_ms;
    tk->tw_bucket = b;
    tk->tw_next = rt_timer_buckets[b];
    tk->tw_pprev = &rt_timer_buckets[b];
    if (tk->tw_next != NULL) {
        tk->tw_next->tw_pprev = &tk->tw_next;
    }
    rt_timer_buckets[b] = tk;
    tk->timer_active = true;
}

static void rt_pool_enqueue_locked(RtTask *tk) {
    int n;
    int idx;
    RtWorkerQueue *q;
    if (tk->queued) {
        return;
    }
    tk->queued = true;
    n = rt_pool_started > 0 ? rt_pool_started : 1;
    if (n > RT_TASK_MAX_WORKERS) {
        n = RT_TASK_MAX_WORKERS;
    }
#if defined(__SANITIZE_THREAD__)
    if (tk->home_worker >= 0 && tk->home_worker < n) {
        idx = tk->home_worker;
    } else {
        idx = n == 1 ? 0 : (int)(rt_pool_rr++ % (uint64_t)n);
    }
#else
    idx = n == 1 ? 0 : (int)(rt_pool_rr++ % (uint64_t)n);
#endif
    q = &rt_pool_q[idx];
    tk->next = NULL;
    tk->qprev = q->tail;
    if (q->tail != NULL) {
        q->tail->next = tk;
    } else {
        q->head = tk;
    }
    q->tail = tk;
#if defined(__SANITIZE_THREAD__)
    (void)pthread_cond_broadcast(&rt_pool_cv);
#else
    (void)pthread_cond_signal(&rt_pool_cv);
#endif
}

static void rt_task_wake_locked_pool(RtTask *tk, bool force) {
    bool enqueue = false;
    (void)pthread_mutex_lock(&tk->mu);
    if (atomic_load(&tk->state) == RT_TASK_WAITING) {
        if (atomic_load(&tk->parked)) {
            tk->wake_pending = true;
        } else {
            atomic_store(&tk->state, RT_TASK_READY);
            tk->wake_pending = false;
            enqueue = true;
        }
    } else if (force) {
        tk->wake_pending = true;
    }
    (void)pthread_mutex_unlock(&tk->mu);
    if (enqueue) {
        rt_pool_enqueue_locked(tk);
    }
}

static void rt_task_wake(RtTask *tk, bool force) {
    if (tk == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&rt_pool_mu);
    rt_task_wake_locked_pool(tk, force);
    (void)pthread_mutex_unlock(&rt_pool_mu);
}

static void rt_advance_timers_locked(void) {
    int64_t now = rt_clock_now_ms();
    int b;
    for (b = 0; b < (int)RT_TIMER_WHEEL; b++) {
        RtTask *tk = rt_timer_buckets[b];
        while (tk != NULL) {
            RtTask *next = tk->tw_next;
            if (tk->deadline_ms <= now) {
                rt_timer_remove_locked(tk);
                rt_task_wake_locked_pool(tk, true);
            }
            tk = next;
        }
    }
}

static int64_t rt_next_timer_wait_locked(void) {
    int64_t now = rt_clock_now_ms();
    int64_t best = -1;
    int b;
    for (b = 0; b < (int)RT_TIMER_WHEEL; b++) {
        RtTask *tk = rt_timer_buckets[b];
        while (tk != NULL) {
            if (best < 0 || tk->deadline_ms < best) {
                best = tk->deadline_ms;
            }
            tk = tk->tw_next;
        }
    }
    if (best < 0) {
        return -1;
    }
    if (best <= now) {
        return 0;
    }
    return best - now;
}

static bool rt_task_timer_cancel(RtTask *tk) {
    bool was;
    (void)pthread_mutex_lock(&rt_pool_mu);
    was = tk->timer_active;
    rt_timer_remove_locked(tk);
    (void)pthread_mutex_unlock(&rt_pool_mu);
    return was;
}

static void rt_task_locals_load(const RtTaskLocals *l) {
    rt_exception = l->exc;
    rt_exception_pending = l->exc_pending;
    rt_exc_nframes = l->exc_nframes;
    rt_exc_total_frames = l->exc_total_frames;
    if (l->exc_nframes > 0u) {
        memcpy(rt_exc_frames, l->exc_frames,
               (size_t)l->exc_nframes * sizeof(RtExcFrame));
    }
    rt_select_top = l->select_top;
    rt_select_depth = l->select_depth;
    rt_scope_top = l->scope_top;
    rt_scope_depth = l->scope_depth;
    rt_call_depth = l->call_depth;
    if (l->call_depth > 0u) {
        memcpy(rt_frames, l->frames,
               (size_t)l->call_depth * sizeof(RtTrapFrame));
    }
}

/* Move the running thread's state into l, leaving the worker clean. */
static void rt_task_locals_save(RtTaskLocals *l) {
    static const RtTaskLocals empty;
    l->exc = rt_exception;
    l->exc_pending = rt_exception_pending;
    l->exc_nframes = rt_exc_nframes > RT_EXC_MAX_FRAMES ? RT_EXC_MAX_FRAMES
                                                        : rt_exc_nframes;
    l->exc_total_frames = rt_exc_total_frames;
    if (l->exc_nframes > 0u) {
        memcpy(l->exc_frames, rt_exc_frames,
               (size_t)l->exc_nframes * sizeof(RtExcFrame));
    }
    l->select_top = rt_select_top;
    l->select_depth = rt_select_depth;
    l->scope_top = rt_scope_top;
    l->scope_depth = rt_scope_depth;
    l->call_depth = rt_call_depth;
    if (rt_call_depth > l->frames_cap) {
        RtTrapFrame *grown = (RtTrapFrame *)realloc(
            l->frames, (size_t)rt_call_depth * sizeof(RtTrapFrame));
        if (grown == NULL) {
            rt_trap_detail(RT_TRAP_R0000, "out of memory");
        }
        l->frames = grown;
        l->frames_cap = rt_call_depth;
    }
    if (rt_call_depth > 0u) {
        memcpy(l->frames, rt_frames,
               (size_t)rt_call_depth * sizeof(RtTrapFrame));
    }
    rt_task_locals_load(&empty);
}

static void rt_sched_switch_to_task(RtTask *tk, ucontext_t *worker_ctx) {
#if defined(AEGIR_CONFIG_ASAN)
    void *fake_stack = NULL;
    if (getcontext(worker_ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context save failed");
    }
    if (!rt_worker_switching) {
        rt_worker_switching = true;
        __sanitizer_start_switch_fiber(&fake_stack, tk->stack,
                                       RT_TASK_STACK_SIZE);
        if (setcontext(&tk->ctx) != 0) {
            rt_trap_detail(RT_TRAP_R0000, "task context restore failed");
        }
    }
    __sanitizer_finish_switch_fiber(fake_stack, NULL, NULL);
    rt_worker_switching = false;
#else
#if defined(__SANITIZE_THREAD__)
    __tsan_switch_to_fiber(tk->tsan_fiber, 0u);
#endif
    if (swapcontext(worker_ctx, &tk->ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context switch failed");
    }
#endif
}

static void rt_task_switch_to_sched(RtTask *tk, ucontext_t *worker_ctx) {
#if defined(AEGIR_CONFIG_ASAN)
    if (getcontext(&tk->ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context save failed");
    }
    if (!tk->resume_flag) {
        tk->resume_flag = true;
        __sanitizer_start_switch_fiber(&tk->asan_fake_stack,
                                       tk->asan_worker_stack,
                                       tk->asan_worker_stack_size);
        if (setcontext(worker_ctx) != 0) {
            rt_trap_detail(RT_TRAP_R0000, "task context restore failed");
        }
    }
    __sanitizer_finish_switch_fiber(tk->asan_fake_stack,
                                    &tk->asan_worker_stack,
                                    &tk->asan_worker_stack_size);
    tk->resume_flag = false;
#else
#if defined(__SANITIZE_THREAD__)
    __tsan_switch_to_fiber(rt_current_worker_fiber, 0u);
#endif
    if (swapcontext(&tk->ctx, worker_ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context switch failed");
    }
#endif
}

static RT_NOINLINE void rt_task_finish_current(RtTask *tk) {
#if defined(AEGIR_CONFIG_ASAN)
    __sanitizer_start_switch_fiber(NULL, tk->asan_worker_stack,
                                   tk->asan_worker_stack_size);
    if (setcontext(rt_current_worker_ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context restore failed");
    }
#else
#if defined(__SANITIZE_THREAD__)
    __tsan_switch_to_fiber(rt_current_worker_fiber, 0u);
#endif
    if (swapcontext(&tk->ctx, rt_current_worker_ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context switch failed");
    }
#endif
}

static void rt_task_park_current(bool cancel_wake, bool has_deadline,
                                 uint64_t deadline_ms) {
    RtTask *tk = rt_task_self();
    if (tk == NULL) {
        return;
    }
    if (has_deadline) {
        (void)pthread_mutex_lock(&rt_pool_mu);
        rt_timer_add_locked(tk, (int64_t)deadline_ms);
        (void)pthread_mutex_unlock(&rt_pool_mu);
    }
    (void)pthread_mutex_lock(&tk->mu);
    tk->cancel_wake = cancel_wake;
    if (tk->wake_pending ||
        (cancel_wake && atomic_load(&tk->cancel_requested))) {
        tk->wake_pending = false;
        tk->cancel_wake = false;
        (void)pthread_mutex_unlock(&tk->mu);
        if (has_deadline) {
            (void)rt_task_timer_cancel(tk);
        }
        return;
    }
    atomic_store(&tk->state, RT_TASK_WAITING);
    atomic_store(&tk->parked, true);
    (void)pthread_mutex_unlock(&tk->mu);
    rt_task_switch_to_sched(tk, rt_current_worker_ctx);
    (void)pthread_mutex_lock(&tk->mu);
    tk->cancel_wake = false;
    (void)pthread_mutex_unlock(&tk->mu);
    if (has_deadline) {
        (void)rt_task_timer_cancel(tk);
    }
}

static void rt_task_yield_current(void) {
    RtTask *tk = rt_task_self();
    if (tk == NULL) {
        (void)sched_yield();
        return;
    }
    tk->yielded = true;
    rt_task_switch_to_sched(tk, rt_current_worker_ctx);
}

static RT_NOINLINE void rt_thread_capture_exception(RtThread *t);

static void rt_task_trampoline(void) {
    RtTask *tk = rt_task_self();
#if defined(AEGIR_CONFIG_ASAN)
    __sanitizer_finish_switch_fiber(NULL, &tk->asan_worker_stack,
                                    &tk->asan_worker_stack_size);
#endif
    tk->entry(tk->arg);
    rt_thread_capture_exception(tk->handle);
    tk->finished = true;
    rt_task_finish_current(tk);
}

static RtTask *rt_pool_pop_locked(int wid) {
    int n = rt_pool_started > 0 ? rt_pool_started : 1;
    int k;
    RtWorkerQueue *q;
    RtTask *tk;
    if (n > RT_TASK_MAX_WORKERS) {
        n = RT_TASK_MAX_WORKERS;
    }
    q = &rt_pool_q[wid];
    if (q->head != NULL) {
        tk = q->head;
        q->head = tk->next;
        if (q->head != NULL) {
            q->head->qprev = NULL;
        } else {
            q->tail = NULL;
        }
        tk->next = NULL;
        tk->qprev = NULL;
        return tk;
    }
#if defined(__SANITIZE_THREAD__)
    (void)k;
    (void)n;
    return NULL;
#else
    for (k = 1; k < n; k++) {
        int j = (wid + k) % n;
        RtWorkerQueue *oq = &rt_pool_q[j];
        if (oq->tail != NULL) {
            tk = oq->tail;
            oq->tail = tk->qprev;
            if (oq->tail != NULL) {
                oq->tail->next = NULL;
            } else {
                oq->head = NULL;
            }
            tk->next = NULL;
            tk->qprev = NULL;
            return tk;
        }
    }
    return NULL;
#endif
}

static void *rt_task_worker_main(void *arg);

static void rt_pool_ensure_workers_locked(void) {
    while (rt_pool_started < rt_pool_desired &&
           rt_pool_started < RT_TASK_MAX_WORKERS) {
        pthread_t th;
        int rc = pthread_create(&th, NULL, rt_task_worker_main,
                                (void *)(uintptr_t)rt_pool_started);
        if (rc != 0) {
            rt_trap_detail(RT_TRAP_R0000, "task worker creation failed");
        }
        (void)pthread_detach(th);
        rt_pool_started++;
    }
}

static void *rt_task_worker_main(void *arg) {
    int wid = (int)(uintptr_t)arg;
    ucontext_t worker_ctx;
#if defined(__SANITIZE_THREAD__)
    rt_current_worker_fiber = __tsan_get_current_fiber();
#endif
    for (;;) {
        RtTask *task;
        (void)pthread_mutex_lock(&rt_pool_mu);
        rt_advance_timers_locked();
        task = rt_pool_pop_locked(wid);
        if (task == NULL) {
            int64_t wait_ms = rt_next_timer_wait_locked();
            if (wait_ms < 0) {
                (void)pthread_cond_wait(&rt_pool_cv, &rt_pool_mu);
            } else if (wait_ms > 0) {
                rt_cond_timedwait_ms(&rt_pool_cv, &rt_pool_mu, wait_ms);
            }
            (void)pthread_mutex_unlock(&rt_pool_mu);
            continue;
        }
        task->queued = false;
        (void)pthread_mutex_unlock(&rt_pool_mu);
        if (task->fresh) {
            int expect = 0;
            if (!atomic_compare_exchange_strong(&task->handle->state,
                                                &expect, 1)) {
                (void)pthread_mutex_lock(&task->handle->mu);
                task->handle->task = NULL;
                (void)pthread_mutex_unlock(&task->handle->mu);
#if defined(__SANITIZE_THREAD__)
                if (task->tsan_fiber != NULL) {
                    __tsan_destroy_fiber(task->tsan_fiber);
                }
#endif
                free(task->stack);
                pthread_mutex_destroy(&task->mu);
                free(task);
                continue;
            }
            task->fresh = false;
#if defined(__SANITIZE_THREAD__)
            task->home_worker = wid;
#endif
        }
#if defined(__SANITIZE_THREAD__)
        if (task->home_worker < 0) {
            task->home_worker = wid;
        }
#endif
        atomic_store(&task->state, RT_TASK_RUNNING);
        rt_current_task = task;
        rt_current_worker_ctx = &worker_ctx;
        rt_task_locals_load(&task->locals);
        rt_sched_switch_to_task(task, &worker_ctx);
        /* Before parked is cleared: from then on another worker may run it. */
        rt_task_locals_save(&task->locals);
        rt_current_task = NULL;
        if (atomic_exchange(&task->parked, false)) {
            bool enqueue = false;
            (void)pthread_mutex_lock(&task->mu);
            if (task->wake_pending ||
                (task->cancel_wake &&
                 atomic_load(&task->cancel_requested))) {
                task->wake_pending = false;
                atomic_store(&task->state, RT_TASK_READY);
                enqueue = true;
            }
            (void)pthread_mutex_unlock(&task->mu);
            if (enqueue) {
                (void)pthread_mutex_lock(&rt_pool_mu);
                rt_pool_enqueue_locked(task);
                (void)pthread_mutex_unlock(&rt_pool_mu);
            }
        }
        if (task->finished) {
            RtThread *h = task->handle;
            (void)atomic_exchange(&h->state, 2);
            (void)pthread_mutex_lock(&h->mu);
            h->done = true;
            h->task = NULL;
            {
                RtWaitNode *node = h->wait_tasks;
                h->wait_tasks = NULL;
                while (node != NULL) {
                    RtWaitNode *next = node->next;
                    node->next = NULL;
                    node->woken = true;
                    rt_task_wake(node->task, true);
                    node = next;
                }
            }
            (void)pthread_cond_broadcast(&h->done_cv);
            (void)pthread_mutex_unlock(&h->mu);
            pthread_mutex_destroy(&task->mu);
#if defined(__SANITIZE_THREAD__)
            if (task->tsan_fiber != NULL) {
                __tsan_destroy_fiber(task->tsan_fiber);
            }
#endif
            free(task->stack);
            free(task->locals.frames);
            free(task);
        } else if (task->yielded) {
            task->yielded = false;
            (void)pthread_mutex_lock(&rt_pool_mu);
            rt_pool_enqueue_locked(task);
            (void)pthread_mutex_unlock(&rt_pool_mu);
        }
    }
    return NULL;
}

static RT_NOINLINE void rt_thread_capture_exception(RtThread *t) {
    RtException ex;
    RtExcFrame frames[RT_EXC_MAX_FRAMES];
    uint32_t n;
    uint32_t total;
    bool detached;
    if (!rt_exception_pending) {
        return;
    }
    ex = rt_exception;
    n = rt_exc_nframes;
    total = rt_exc_total_frames;
    if (n > RT_EXC_MAX_FRAMES) {
        n = RT_EXC_MAX_FRAMES;
    }
    if (n > 0) {
        memcpy(frames, rt_exc_frames, (size_t)n * sizeof(RtExcFrame));
    }
    rt_exc_clear();
    (void)pthread_mutex_lock(&t->mu);
    t->exc = ex;
    if (n > 0) {
        memcpy(t->exc_frames, frames, (size_t)n * sizeof(RtExcFrame));
    }
    t->exc_nframes = n;
    t->exc_total_frames = total;
    t->has_exc = true;
    detached = t->detached;
    (void)pthread_mutex_unlock(&t->mu);
    if (detached) {
        rt_exc_set_frames(frames, n, total);
        rt_exc_trap_uncaught();
    }
}

static RT_NOINLINE void rt_thread_take_exception(RtThread *t) {
    RtException ex;
    RtExcFrame frames[RT_EXC_MAX_FRAMES];
    uint32_t n = 0;
    uint32_t total = 0;
    bool has = false;
    (void)pthread_mutex_lock(&t->mu);
    if (t->has_exc) {
        ex = t->exc;
        n = t->exc_nframes;
        total = t->exc_total_frames;
        if (n > RT_EXC_MAX_FRAMES) {
            n = RT_EXC_MAX_FRAMES;
        }
        if (n > 0) {
            memcpy(frames, t->exc_frames, (size_t)n * sizeof(RtExcFrame));
        }
        t->has_exc = false;
        has = true;
    }
    (void)pthread_mutex_unlock(&t->mu);
    if (has && !rt_exception_pending) {
        rt_exception = ex;
        rt_exception_pending = true;
        rt_exc_set_frames(frames, n, total);
    }
}

static void rt_thread_destroy(RtThread *t) {
    (void)pthread_cond_destroy(&t->done_cv);
    (void)pthread_mutex_destroy(&t->mu);
    free(t);
}

static void *rt_thread_main(void *p) {
    RtThread *t = (RtThread *)p;
    bool should_free = false;
    t->entry(t->arg);
    rt_thread_capture_exception(t);
    (void)pthread_mutex_lock(&t->mu);
    t->done = true;
    pthread_cond_broadcast(&t->done_cv);
    {
        RtWaitNode *node = t->wait_tasks;
        t->wait_tasks = NULL;
        while (node != NULL) {
            RtWaitNode *next = node->next;
            node->next = NULL;
            node->woken = true;
            rt_task_wake(node->task, true);
            node = next;
        }
    }
    /* Joined threads are reclaimed by rt_thread_join_impl after pthread_join
     * returns. Detached OS threads self-free here once consumed is also set. */
    if (!t->is_task && t->detached && t->consumed) {
        should_free = true;
    }
    (void)pthread_mutex_unlock(&t->mu);
    if (should_free) {
        rt_thread_destroy(t);
    }
    return NULL;
}

static RtThread *rt_thread_alloc(rt_thread_entry entry, void *arg,
                                 bool is_task) {
    RtThread *t;
    if (entry == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null thread entry");
    }
    t = (RtThread *)calloc(1, sizeof(RtThread));
    if (t == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    if (pthread_mutex_init(&t->mu, NULL) != 0 ||
        pthread_cond_init(&t->done_cv, NULL) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "thread state init failed");
    }
    t->entry = entry;
    t->arg = arg;
    t->started = false;
    t->is_task = is_task;
    t->done = false;
    atomic_init(&t->cancel_requested, false);
    atomic_init(&t->state, is_task ? 0 : 1);
    return t;
}

RtThread *rt_thread_spawn(rt_thread_entry entry, void *arg) {
    RtThread *t = rt_thread_alloc(entry, arg, false);
    int rc;
    t->started = true;
    rc = pthread_create(&t->tid, NULL, rt_thread_main, t);
    if (rc != 0) {
        rt_thread_destroy(t);
        rt_trap_detail(RT_TRAP_R0004, NULL);
    }
    return t;
}

RtThread *rt_task_spawn(rt_thread_entry entry, void *arg) {
    RtThread *t = rt_thread_alloc(entry, arg, true);
    RtTask *tk = (RtTask *)calloc(1, sizeof(RtTask));
    if (tk == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    if (pthread_mutex_init(&tk->mu, NULL) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task mutex init failed");
    }
    tk->entry = entry;
    tk->arg = arg;
    tk->handle = t;
    tk->stack = (uint8_t *)malloc(RT_TASK_STACK_SIZE);
    if (tk->stack == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "task stack allocation failed");
    }
#if defined(__SANITIZE_THREAD__)
    tk->tsan_fiber = __tsan_create_fiber(0u);
    if (tk->tsan_fiber == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "task fiber creation failed");
    }
#endif
    atomic_init(&tk->state, RT_TASK_RUNNING);
    atomic_init(&tk->cancel_requested, false);
    tk->fresh = true;
    tk->home_worker = -1;
    atomic_init(&tk->parked, false);
    if (getcontext(&tk->ctx) != 0) {
        rt_trap_detail(RT_TRAP_R0000, "task context init failed");
    }
    tk->ctx.uc_stack.ss_sp = tk->stack;
    tk->ctx.uc_stack.ss_size = RT_TASK_STACK_SIZE;
    tk->ctx.uc_link = NULL;
    makecontext(&tk->ctx, rt_task_trampoline, 0);
    t->started = true;
    {
        uint64_t id;
        (void)pthread_mutex_lock(&rt_pool_mu);
        id = rt_task_next_id++;
        tk->id = id;
        t->task = tk;
        rt_pool_ensure_workers_locked();
        rt_pool_enqueue_locked(tk);
        (void)pthread_mutex_unlock(&rt_pool_mu);
    }
    return (RtThread *)rt_register(t);
}

void rt_task_set_workers(int32_t workers) {
    int n = workers < 1 ? 1 : (workers > RT_TASK_MAX_WORKERS
                                   ? RT_TASK_MAX_WORKERS
                                   : (int)workers);
    (void)pthread_mutex_lock(&rt_pool_mu);
    rt_pool_desired = n;
    if (rt_pool_started > 0 || rt_pool_desired > 0) {
        if (rt_pool_started > 0) {
            rt_pool_ensure_workers_locked();
        }
    }
    (void)pthread_mutex_unlock(&rt_pool_mu);
}

static bool rt_wait_handle_done(RtThread *t, int64_t timeout_ms,
                                bool cancel_aware, bool *timed_out) {
    bool has_deadline = timeout_ms > 0;
    int64_t deadline = 0;
    if (timed_out != NULL) {
        *timed_out = false;
    }
    if (has_deadline) {
        int64_t now = rt_clock_now_ms();
        deadline = now > INT64_MAX - timeout_ms ? INT64_MAX
                                                : now + timeout_ms;
    }
    (void)pthread_mutex_lock(&t->mu);
    if (t->done) {
        (void)pthread_mutex_unlock(&t->mu);
        return true;
    }
    if (rt_task_self() != NULL) {
        while (!t->done) {
            RtWaitNode node;
            if (has_deadline && rt_clock_now_ms() >= deadline) {
                if (timed_out != NULL) {
                    *timed_out = true;
                }
                (void)pthread_mutex_unlock(&t->mu);
                return false;
            }
            if (cancel_aware &&
                atomic_load(&rt_task_self()->cancel_requested)) {
                if (timed_out != NULL) {
                    *timed_out = true;
                }
                (void)pthread_mutex_unlock(&t->mu);
                return false;
            }
            rt_waitnode_push(&node, &t->wait_tasks);
            (void)pthread_mutex_unlock(&t->mu);
            rt_task_park_current(cancel_aware, has_deadline,
                                 (uint64_t)deadline);
            (void)pthread_mutex_lock(&t->mu);
            if (!node.woken) {
                (void)rt_waitnode_remove(&node, &t->wait_tasks);
            }
        }
        (void)pthread_mutex_unlock(&t->mu);
        return true;
    }
    while (!t->done) {
        if (has_deadline) {
            int64_t rem;
            if (rt_clock_now_ms() >= deadline) {
                if (timed_out != NULL) {
                    *timed_out = true;
                }
                (void)pthread_mutex_unlock(&t->mu);
                return false;
            }
            rem = deadline - rt_clock_now_ms();
            rt_cond_timedwait_ms(&t->done_cv, &t->mu, rem);
        } else {
            (void)pthread_cond_wait(&t->done_cv, &t->mu);
        }
    }
    (void)pthread_mutex_unlock(&t->mu);
    return true;
}

bool rt_task_await_timeout(RtThread *t, int64_t timeout_ms) {
    bool timed = false;
    if (t == NULL || !t->is_task) {
        return false;
    }
    (void)pthread_mutex_lock(&t->mu);
    if (t->done) {
        (void)pthread_mutex_unlock(&t->mu);
        return true;
    }
    (void)pthread_mutex_unlock(&t->mu);
    if (timeout_ms <= 0) {
        return false;
    }
    return rt_wait_handle_done(t, timeout_ms, true, &timed);
}

static void rt_thread_join_impl(RtThread *t, bool from_scope) {
    bool timed = false;
    bool is_task;
    bool is_scoped;
    pthread_t tid;
    if (t == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null thread handle");
    }
    (void)pthread_mutex_lock(&t->mu);
    if (t->joined || t->detached) {
        bool free_now = false;
        if (from_scope && !t->is_task) {
            t->consumed = true;
            free_now = t->done;
        }
        (void)pthread_mutex_unlock(&t->mu);
        if (free_now) {
            rt_thread_destroy(t);
        }
        if (from_scope) {
            return;
        }
        rt_trap_detail(RT_TRAP_R0000, "invalid thread join");
    }
    t->joined = true;
    is_task = t->is_task;
    is_scoped = t->scoped;
    tid = t->tid;
    if (!is_scoped || from_scope) {
        t->consumed = true;
    }
    (void)pthread_mutex_unlock(&t->mu);
    (void)rt_wait_handle_done(t, 0, false, &timed);
    if (!is_task) {
        if (pthread_join(tid, NULL) != 0) {
            rt_trap_detail(RT_TRAP_R0000, "thread join failed");
        }
    }
    rt_thread_take_exception(t);
    if (!is_task && (!is_scoped || from_scope)) {
        rt_thread_destroy(t);
    }
}

void rt_thread_join(RtThread *t) {
    rt_thread_join_impl(t, false);
}

void rt_thread_detach(RtThread *t) {
    bool is_task;
    bool is_scoped;
    bool free_now = false;
    pthread_t tid;
    if (t == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null thread handle");
    }
    (void)pthread_mutex_lock(&t->mu);
    if (t->joined || t->detached) {
        (void)pthread_mutex_unlock(&t->mu);
        rt_trap_detail(RT_TRAP_R0000, "invalid thread detach");
    }
    /* A child that ended with an exception before this point saw itself as
     * joinable and left the report to us; one that ends later sees detached
     * and traps by itself. The lock makes it exactly one of the two. */
    if (t->has_exc) {
        RtExcFrame frames[RT_EXC_MAX_FRAMES];
        uint32_t n = t->exc_nframes;
        uint32_t total = t->exc_total_frames;
        if (n > 0u) {
            memcpy(frames, t->exc_frames, (size_t)n * sizeof(RtExcFrame));
        }
        (void)pthread_mutex_unlock(&t->mu);
        rt_exc_set_frames(frames, n, total);
        rt_exc_trap_uncaught();
    }
    t->detached = true;
    is_task = t->is_task;
    is_scoped = t->scoped;
    tid = t->tid;
    (void)pthread_mutex_unlock(&t->mu);
    if (!is_task) {
        if (pthread_detach(tid) != 0) {
            rt_trap_detail(RT_TRAP_R0000, "thread detach failed");
        }
    }
    if (!is_task && !is_scoped) {
        (void)pthread_mutex_lock(&t->mu);
        t->consumed = true;
        free_now = t->done;
        (void)pthread_mutex_unlock(&t->mu);
        if (free_now) {
            rt_thread_destroy(t);
        }
    }
}

bool rt_task_cancel(RtThread *t) {
    int expect = 0;
    int cur;
    if (t == NULL || !t->is_task) {
        return false;
    }
    if (atomic_compare_exchange_strong(&t->state, &expect, 3)) {
        (void)pthread_mutex_lock(&t->mu);
        t->done = true;
        {
            RtWaitNode *node = t->wait_tasks;
            t->wait_tasks = NULL;
            while (node != NULL) {
                RtWaitNode *next = node->next;
                node->next = NULL;
                node->woken = true;
                rt_task_wake(node->task, true);
                node = next;
            }
        }
        (void)pthread_cond_broadcast(&t->done_cv);
        (void)pthread_mutex_unlock(&t->mu);
        return true;
    }
    cur = atomic_load(&t->state);
    if (cur == 0 || cur == 1) {
        bool cw = false;
        RtTask *tk = NULL;
        (void)pthread_mutex_lock(&t->mu);
        tk = t->task;
        if (tk != NULL) {
            atomic_store(&tk->cancel_requested, true);
            (void)pthread_mutex_lock(&tk->mu);
            cw = tk->cancel_wake;
            (void)pthread_mutex_unlock(&tk->mu);
        }
        if (tk != NULL && cw) {
            rt_task_wake(tk, true);
        }
        (void)pthread_mutex_unlock(&t->mu);
        return true;
    }
    return false;
}

bool rt_task_cancelled(void) {
    RtTask *tk = rt_task_self();
    if (tk == NULL) {
        return false;
    }
    return atomic_load(&tk->cancel_requested);
}

bool rt_task_sleep_ms(int64_t ms) {
    RtTask *tk = rt_task_self();
    if (tk != NULL) {
        int64_t deadline;
        if (ms <= 0) {
            if (atomic_load(&tk->cancel_requested)) {
                return false;
            }
            rt_task_yield_current();
            return !atomic_load(&tk->cancel_requested);
        }
        if (atomic_load(&tk->cancel_requested)) {
            return false;
        }
        deadline = rt_timer_after(ms);
        rt_task_park_current(true, true, (uint64_t)deadline);
        return !atomic_load(&tk->cancel_requested);
    }
    if (ms <= 0) {
        if (rt_task_cancelled()) {
            return false;
        }
        (void)sched_yield();
        return true;
    }
    while (ms > 0) {
        int64_t chunk = ms > 10 ? 10 : ms;
        struct timespec ts;
        if (rt_task_cancelled()) {
            return false;
        }
        ts.tv_sec = (time_t)(chunk / 1000);
        ts.tv_nsec = (long)((chunk % 1000) * 1000000);
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        }
        ms -= chunk;
    }
    return !rt_task_cancelled();
}

bool rt_timer_wait(int64_t deadline_ms) {
    RtTask *tk = rt_task_self();
    if (tk != NULL) {
        if (atomic_load(&tk->cancel_requested)) {
            return false;
        }
        if (rt_clock_now_ms() >= deadline_ms) {
            return true;
        }
        rt_task_park_current(true, true, (uint64_t)deadline_ms);
        return !atomic_load(&tk->cancel_requested);
    }
    for (;;) {
        int64_t now = rt_clock_now_ms();
        int64_t rem;
        struct timespec ts;
        if (now >= deadline_ms) {
            return true;
        }
        rem = deadline_ms - now;
        if (rem > 10) {
            rem = 10;
        }
        ts.tv_sec = (time_t)(rem / 1000);
        ts.tv_nsec = (long)((rem % 1000) * 1000000);
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        }
    }
}

void rt_thread_yield(void) {
    if (rt_task_self() != NULL) {
        rt_task_yield_current();
    } else {
        (void)sched_yield();
    }
}

/* Scoped threads: each lexical `scope` block owns a per-thread frame that
 * records every `spawn` evaluated inside it and joins pending threads at
 * scope exit (including early return/break/continue/`?` cleanup). */
typedef struct RtScopeFrame {
    RtThread **threads;
    size_t n;
    size_t cap;
    struct RtScopeFrame *prev;
} RtScopeFrame;

#define RT_SCOPE_MAX_DEPTH 64u

void rt_scope_enter(void) {
    RtScopeFrame *f;
    if (rt_scope_depth >= RT_SCOPE_MAX_DEPTH) {
        rt_trap_detail(RT_TRAP_R0000, "scope nesting overflow");
    }
    f = (RtScopeFrame *)calloc(1, sizeof(RtScopeFrame));
    if (f == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "out of memory");
    }
    f->prev = rt_scope_top;
    rt_scope_top = f;
    rt_scope_depth++;
}

void rt_scope_track(RtThread *t) {
    RtScopeFrame *f = rt_scope_top;
    if (f == NULL || t == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "invalid scope thread tracking");
    }
    if (f->n == f->cap) {
        size_t new_cap = f->cap == 0 ? 4u : f->cap * 2u;
        RtThread **tmp;
        if (new_cap > SIZE_MAX / sizeof(RtThread *)) {
            rt_trap_detail(RT_TRAP_R0000, "scope thread overflow");
        }
        tmp = (RtThread **)realloc(f->threads,
                                   new_cap * sizeof(RtThread *));
        if (tmp == NULL) {
            rt_trap_detail(RT_TRAP_R0000, "out of memory");
        }
        f->threads = tmp;
        f->cap = new_cap;
    }
    (void)pthread_mutex_lock(&t->mu);
    t->scoped = true;
    (void)pthread_mutex_unlock(&t->mu);
    f->threads[f->n++] = t;
}

void rt_scope_exit(void) {
    RtScopeFrame *f = rt_scope_top;
    size_t i;
    if (f == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "scope exit without scope enter");
    }
    rt_scope_top = f->prev;
    rt_scope_depth--;
    for (i = 0; i < f->n; i++) {
        rt_thread_join_impl(f->threads[i], true);
    }
    free(f->threads);
    free(f);
}

/* ------------------------------------------------------------------ */
/* Tracked heap objects and buffers (stdlib collections/text support)  */
/* ------------------------------------------------------------------ */

#define RT_TRACK_BUCKETS 1024u
#define RT_SLAB_CHUNK_SIZE (64u * 1024u)
#define RT_SLAB_MAX_ALLOC (16u * 1024u)
#define RT_SLAB_ALIGN 16u

typedef struct RtTrackNode {
    void *ptr;
    rt_free_fn free_fn;
    void *free_ctx;
    struct RtTrackNode *next;
} RtTrackNode;

typedef struct RtSlabChunk {
    struct RtSlabChunk *next;
} RtSlabChunk;

static pthread_mutex_t rt_track_mu = PTHREAD_MUTEX_INITIALIZER;
static RtTrackNode *rt_track_buckets[RT_TRACK_BUCKETS];
static RtSlabChunk *rt_slab_head = NULL;
static uint8_t *rt_slab_cur = NULL;
static uint8_t *rt_slab_end = NULL;
static pthread_once_t rt_track_once = PTHREAD_ONCE_INIT;

static size_t rt_track_hash(const void *ptr) {
    uintptr_t v = (uintptr_t)ptr >> 4;
    v ^= v >> 16;
    return (size_t)(v & (RT_TRACK_BUCKETS - 1u));
}

static size_t rt_slab_align_up(size_t n) {
    size_t mask = RT_SLAB_ALIGN - 1u;
    if (n > SIZE_MAX - mask) {
        return 0u;
    }
    return (n + mask) & ~mask;
}

static void rt_track_cleanup(void) {
    RtTrackNode *buckets[RT_TRACK_BUCKETS];
    RtSlabChunk *slabs;
    size_t i;
    (void)pthread_mutex_lock(&rt_track_mu);
    memcpy(buckets, rt_track_buckets, sizeof(buckets));
    memset(rt_track_buckets, 0, sizeof(rt_track_buckets));
    slabs = rt_slab_head;
    rt_slab_head = NULL;
    rt_slab_cur = NULL;
    rt_slab_end = NULL;
    (void)pthread_mutex_unlock(&rt_track_mu);
    for (i = 0; i < RT_TRACK_BUCKETS; i++) {
        RtTrackNode *n = buckets[i];
        while (n != NULL) {
            RtTrackNode *next = n->next;
            n->free_fn(n->ptr, n->free_ctx);
            free(n);
            n = next;
        }
    }
    while (slabs != NULL) {
        RtSlabChunk *next = slabs->next;
        free(slabs);
        slabs = next;
    }
}

static void rt_track_register_atexit(void) {
    (void)atexit(rt_track_cleanup);
}

/* Ask for huge pages behind a large fresh allocation: first touching memory
 * in 4 KiB pages costs more than filling it. Only a hint, and only for whole
 * huge pages that lie inside the allocation. */
static void rt_prefer_huge_pages(void *ptr, size_t bytes) {
#ifdef MADV_HUGEPAGE
    const uintptr_t page = (uintptr_t)2u * 1024u * 1024u;
    if (bytes >= (size_t)(4u * page)) {
        uintptr_t start = ((uintptr_t)ptr + page - 1u) & ~(page - 1u);
        uintptr_t end = ((uintptr_t)ptr + bytes) & ~(page - 1u);
        int saved = errno;
        (void)madvise((void *)start, (size_t)(end - start), MADV_HUGEPAGE);
        errno = saved;
    }
#else
    (void)ptr;
    (void)bytes;
#endif
}

static void *rt_alloc_zeroed(size_t size) {
    size_t bytes = size == 0 ? 1u : size;
    rt_alloc_fn fn;
    void *ctx;
    void *ptr;
    if (rt_talloc.active) {
        fn = rt_talloc.alloc_fn != NULL ? rt_talloc.alloc_fn
                                        : rt_default_alloc;
        ctx = rt_talloc.alloc_fn != NULL ? rt_talloc.ctx : NULL;
        ptr = fn(bytes, ctx);
        if (ptr != NULL) {
            memset(ptr, 0, bytes);
            rt_talloc.count++;
            rt_talloc.bytes += (uint64_t)bytes;
            (void)atomic_fetch_add_explicit(&rt_allocs, 1u,
                                            memory_order_relaxed);
            (void)atomic_fetch_add_explicit(&rt_bytes, (uint64_t)bytes,
                                            memory_order_relaxed);
        }
        return ptr;
    }
    if (!atomic_load_explicit(&rt_has_hooks, memory_order_acquire)) {
        ptr = calloc(1u, bytes);
        if (ptr != NULL) {
            rt_prefer_huge_pages(ptr, bytes);
            (void)atomic_fetch_add_explicit(&rt_allocs, 1u,
                                            memory_order_relaxed);
            (void)atomic_fetch_add_explicit(&rt_bytes, (uint64_t)bytes,
                                            memory_order_relaxed);
        }
        return ptr;
    }
    (void)pthread_mutex_lock(&rt_alloc_mu);
    fn = rt_alloc_hook;
    ctx = rt_alloc_ctx;
    if (fn != NULL) {
        ptr = fn(bytes, ctx);
        if (ptr != NULL) {
            memset(ptr, 0, bytes);
        }
    } else {
        ptr = calloc(1u, bytes);
    }
    if (ptr != NULL) {
        (void)atomic_fetch_add_explicit(&rt_allocs, 1u,
                                        memory_order_relaxed);
        (void)atomic_fetch_add_explicit(&rt_bytes, (uint64_t)bytes,
                                        memory_order_relaxed);
    }
    (void)pthread_mutex_unlock(&rt_alloc_mu);
    return ptr;
}

static void *rt_track_alloc_raw(size_t size, bool zeroed) {
    void *ptr;
    RtTrackNode *node;
    size_t bucket;
    pthread_once(&rt_track_once, rt_track_register_atexit);
    ptr = zeroed ? rt_alloc_zeroed(size) : rt_alloc(size == 0 ? 1u : size);
    if (ptr == NULL) {
        return NULL;
    }
    node = (RtTrackNode *)malloc(sizeof(RtTrackNode));
    if (node == NULL) {
        rt_free(ptr);
        return NULL;
    }
    node->ptr = ptr;
    rt_current_free_hook(&node->free_fn, &node->free_ctx);
    bucket = rt_track_hash(ptr);
    (void)pthread_mutex_lock(&rt_track_mu);
    node->next = rt_track_buckets[bucket];
    rt_track_buckets[bucket] = node;
    (void)pthread_mutex_unlock(&rt_track_mu);
    return ptr;
}

static void *rt_track_alloc_zeroed(size_t size) {
    return rt_track_alloc_raw(size, true);
}

static void *rt_slab_alloc_raw(size_t size, bool zeroed) {
    size_t bytes = size == 0 ? 1u : size;
    size_t aligned;
    uint8_t *ptr;
    if (bytes > RT_SLAB_MAX_ALLOC || rt_talloc.active ||
        atomic_load_explicit(&rt_has_hooks, memory_order_acquire)) {
        return rt_track_alloc_raw(bytes, zeroed);
    }
    aligned = rt_slab_align_up(bytes);
    if (aligned == 0u || aligned > RT_SLAB_MAX_ALLOC) {
        return rt_track_alloc_raw(bytes, zeroed);
    }
    pthread_once(&rt_track_once, rt_track_register_atexit);
    (void)pthread_mutex_lock(&rt_track_mu);
    if (rt_slab_cur == NULL ||
        aligned > (size_t)(rt_slab_end - rt_slab_cur)) {
        RtSlabChunk *chunk = (RtSlabChunk *)malloc(RT_SLAB_CHUNK_SIZE);
        uintptr_t start;
        if (chunk == NULL) {
            (void)pthread_mutex_unlock(&rt_track_mu);
            return NULL;
        }
        chunk->next = rt_slab_head;
        rt_slab_head = chunk;
        start = ((uintptr_t)chunk + sizeof(RtSlabChunk) +
                 (RT_SLAB_ALIGN - 1u)) &
                ~(uintptr_t)(RT_SLAB_ALIGN - 1u);
        rt_slab_cur = (uint8_t *)start;
        rt_slab_end = (uint8_t *)chunk + RT_SLAB_CHUNK_SIZE;
    }
    ptr = rt_slab_cur;
    rt_slab_cur += aligned;
    (void)pthread_mutex_unlock(&rt_track_mu);
    if (zeroed) {
        memset(ptr, 0, bytes);
    }
    return ptr;
}

static void *rt_slab_alloc_zeroed(size_t size) {
    return rt_slab_alloc_raw(size, true);
}

static bool rt_track_free(void *ptr) {
    RtTrackNode **pp;
    size_t bucket;
    if (ptr == NULL) {
        return false;
    }
    bucket = rt_track_hash(ptr);
    (void)pthread_mutex_lock(&rt_track_mu);
    pp = &rt_track_buckets[bucket];
    while (*pp != NULL) {
        if ((*pp)->ptr == ptr) {
            RtTrackNode *found = *pp;
            *pp = found->next;
            (void)pthread_mutex_unlock(&rt_track_mu);
            found->free_fn(found->ptr, found->free_ctx);
            free(found);
            return true;
        }
        pp = &(*pp)->next;
    }
    (void)pthread_mutex_unlock(&rt_track_mu);
    return false;
}

void *rt_box_alloc(size_t size) {
    void *ptr = rt_slab_alloc_zeroed(size);
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0013);
    }
    return ptr;
}

void *rt_box_alloc_owned(size_t size) {
    void *ptr = rt_calloc(1u, size == 0 ? 1u : size);
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0013);
    }
    return ptr;
}

void rt_box_free(void *ptr) {
    if (ptr != NULL) {
        rt_free(ptr);
    }
}

void *rt_ffi_alloc(uint64_t size) {
    if (size > (uint64_t)SIZE_MAX) {
        return NULL;
    }
    return rt_calloc(1u, (size_t)size);
}

void rt_ffi_free(void *ptr) {
    rt_free(ptr);
}

void *ag_alloc(uint64_t size) {
    return rt_ffi_alloc(size);
}

void ag_free(void *ptr) {
    rt_ffi_free(ptr);
}

uint64_t rt_ffi_strlen(void *s) {
    if (s == NULL) {
        return 0;
    }
    return (uint64_t)strlen((const char *)s);
}

static uint8_t *rt_str_alloc(size_t n) {
    RtStrHeader *hdr;
    uint8_t *data;
    if (n > (size_t)RT_STR_LEN_MASK ||
        n > SIZE_MAX - sizeof(RtStrHeader) - 1u) {
        rt_trap(RT_TRAP_R0013);
    }
    hdr = (RtStrHeader *)rt_alloc(sizeof(RtStrHeader) + n + 1u);
    if (hdr == NULL) {
        rt_trap(RT_TRAP_R0013);
    }
    atomic_init(&hdr->rc, 1u);
    hdr->pad0 = 0u;
    hdr->pad1 = 0u;
    data = (uint8_t *)(hdr + 1);
    data[n] = '\0';
    return data;
}

void rt_str_free_slow(const uint8_t *ptr) {
    RtStrHeader *hdr = (RtStrHeader *)(uintptr_t)(ptr - sizeof(RtStrHeader));
    atomic_thread_fence(memory_order_acquire);
    rt_free(hdr);
}

void rt_str_retain(const uint8_t *ptr, uint32_t len) {
    rt_str_retain_fast(ptr, len);
}

void rt_str_release(const uint8_t *ptr, uint32_t len) {
    rt_str_release_fast(ptr, len);
}

void rt_ffi_str_copy(void *s, const uint8_t **out_ptr, uint32_t *out_len) {
    const char *cs = (const char *)s;
    size_t n;
    uint8_t *buf;
    if (out_ptr != NULL) {
        *out_ptr = (const uint8_t *)"";
    }
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (cs == NULL) {
        return;
    }
    n = strlen(cs);
    if (n > 65535u) {
        rt_trap(RT_TRAP_R0013);
    }
    if (n == 0) {
        return;
    }
    buf = rt_str_alloc(n);
    memcpy(buf, cs, n);
    if (out_ptr != NULL) {
        *out_ptr = buf;
    }
    if (out_len != NULL) {
        *out_len = (uint32_t)n | RT_STR_OWNED_BIT;
    }
}

void *rt_ffi_str_to_cstr(const uint8_t *ptr, uint32_t len) {
    uint32_t real_len = len & RT_STR_LEN_MASK;
    char *buf;
    size_t i;
    if (real_len > 0 && ptr == NULL) {
        return NULL;
    }
    for (i = 0; i < (size_t)real_len; i++) {
        if (ptr[i] == 0u) {
            return NULL; /* C strings cannot represent embedded NUL bytes. */
        }
    }
    buf = (char *)rt_alloc((size_t)real_len + 1u);
    if (buf == NULL) {
        return NULL;
    }
    if (real_len > 0) {
        memcpy(buf, ptr, (size_t)real_len);
    }
    buf[real_len] = '\0';
    return buf;
}

/* ------------------------------------------------------------------ */
/* Slot buffers                                                       */
/* ------------------------------------------------------------------ */

/* Handles come from chunks that live until process exit and are reused after
 * rt_buf_release, so a program that creates many short-lived collections does not
 * grow. Each handle records its own storage, which keeps growth and release
 * free of the shared tracking table. */
#define RT_BUF_CHUNK_NODES 128u
#define RT_BUF_CACHE_MAX 512u

typedef struct RtBufNode {
    RtBuf buf; /* first: generated code sees only this part */
    size_t bytes;
    rt_free_fn free_fn; /* NULL: default allocator */
    void *free_ctx;
    struct RtBufNode *next;
    bool live;
} RtBufNode;

typedef struct RtBufChunk {
    struct RtBufChunk *next;
    RtBufNode nodes[RT_BUF_CHUNK_NODES];
} RtBufChunk;

typedef struct RtBufCache {
    RtBufNode *head;
    size_t count;
    bool registered;
} RtBufCache;

static pthread_mutex_t rt_buf_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t rt_buf_once = PTHREAD_ONCE_INIT;
static pthread_key_t rt_buf_key;
static bool rt_buf_key_ok = false;
static RtBufChunk *rt_buf_chunks = NULL;
static RtBufNode *rt_buf_spare = NULL;
static _Thread_local RtBufCache rt_buf_cache;

static void rt_buf_drop_storage(RtBufNode *node) {
    uint8_t *slots = node->buf.slots;
    if (slots == NULL) {
        return;
    }
    node->buf.slots = NULL;
    node->buf.cap = 0;
    node->bytes = 0;
    if (node->free_fn != NULL) {
        node->free_fn(slots, node->free_ctx);
    } else {
        rt_default_free(slots, NULL);
    }
}

static void rt_buf_cleanup(void) {
    RtBufChunk *chunk;
    (void)pthread_mutex_lock(&rt_buf_mu);
    chunk = rt_buf_chunks;
    rt_buf_chunks = NULL;
    rt_buf_spare = NULL;
    rt_buf_cache.head = NULL;
    rt_buf_cache.count = 0;
    (void)pthread_mutex_unlock(&rt_buf_mu);
    while (chunk != NULL) {
        RtBufChunk *next = chunk->next;
        size_t i;
#if defined(__SANITIZE_ADDRESS__)
        /* Let the leak checker see the storage of buffers nobody released. */
        if (getenv("AEGIR_RT_BUF_LEAKS") != NULL) {
            free(chunk);
            chunk = next;
            continue;
        }
#endif
        for (i = 0; i < RT_BUF_CHUNK_NODES; i++) {
            rt_buf_drop_storage(&chunk->nodes[i]);
        }
        free(chunk);
        chunk = next;
    }
}

/* Give `keep`-exceeding cached handles of this thread back to all threads. */
static void rt_buf_cache_spill(RtBufCache *cache, size_t keep) {
    RtBufNode *first = cache->head;
    RtBufNode *last;
    if (cache->count <= keep) {
        return;
    }
    last = first;
    cache->count--;
    while (cache->count > keep) {
        last = last->next;
        cache->count--;
    }
    cache->head = last->next;
    (void)pthread_mutex_lock(&rt_buf_mu);
    if (rt_buf_chunks != NULL) {
        last->next = rt_buf_spare;
        rt_buf_spare = first;
    }
    (void)pthread_mutex_unlock(&rt_buf_mu);
}

static void rt_buf_thread_exit(void *arg) {
    (void)arg;
    rt_buf_cache_spill(&rt_buf_cache, 0);
    rt_buf_cache.registered = false;
}

static void rt_buf_init(void) {
    rt_buf_key_ok = pthread_key_create(&rt_buf_key, rt_buf_thread_exit) == 0;
    (void)atexit(rt_buf_cleanup);
}

static bool rt_buf_cache_refill(RtBufCache *cache) {
    pthread_once(&rt_buf_once, rt_buf_init);
    if (!cache->registered) {
        cache->registered = true;
        if (rt_buf_key_ok) {
            (void)pthread_setspecific(rt_buf_key, cache);
        }
    }
    (void)pthread_mutex_lock(&rt_buf_mu);
    while (rt_buf_spare != NULL && cache->count < RT_BUF_CHUNK_NODES) {
        RtBufNode *node = rt_buf_spare;
        rt_buf_spare = node->next;
        node->next = cache->head;
        cache->head = node;
        cache->count++;
    }
    if (cache->head == NULL) {
        RtBufChunk *chunk = (RtBufChunk *)calloc(1u, sizeof(RtBufChunk));
        size_t i;
        if (chunk == NULL) {
            (void)pthread_mutex_unlock(&rt_buf_mu);
            return false;
        }
        chunk->next = rt_buf_chunks;
        rt_buf_chunks = chunk;
        for (i = RT_BUF_CHUNK_NODES; i > 0; i--) {
            chunk->nodes[i - 1u].next = cache->head;
            cache->head = &chunk->nodes[i - 1u];
        }
        cache->count = RT_BUF_CHUNK_NODES;
    }
    (void)pthread_mutex_unlock(&rt_buf_mu);
    return true;
}

RtBuf *rt_buf_new(void) {
    RtBufCache *cache = &rt_buf_cache;
    RtBufNode *node;
    if (cache->head == NULL && !rt_buf_cache_refill(cache)) {
        rt_trap(RT_TRAP_R0013);
    }
    node = cache->head;
    cache->head = node->next;
    cache->count--;
    node->live = true;
    return &node->buf;
}

/* Grow `node` to `bytes` of storage. New bytes are zero when `zeroed`. */
static void rt_buf_grow(RtBufNode *node, size_t bytes, bool zeroed) {
    uint8_t *next;
    bool plain = !rt_talloc.active &&
                 !atomic_load_explicit(&rt_has_hooks, memory_order_acquire);
    if (plain && node->free_fn == NULL) {
        next = node->buf.slots == NULL && zeroed
                   ? (uint8_t *)calloc(1u, bytes)
                   : (uint8_t *)realloc(node->buf.slots, bytes);
        if (next == NULL) {
            rt_trap(RT_TRAP_R0013);
        }
        if (zeroed && node->bytes > 0) {
            memset(next + node->bytes, 0, bytes - node->bytes);
        }
        (void)atomic_fetch_add_explicit(&rt_allocs, 1u, memory_order_relaxed);
        (void)atomic_fetch_add_explicit(&rt_bytes,
                                        (uint64_t)(bytes - node->bytes),
                                        memory_order_relaxed);
    } else {
        size_t old = node->bytes;
        next = (uint8_t *)rt_alloc_zeroed(bytes);
        if (next == NULL) {
            rt_trap(RT_TRAP_R0013);
        }
        if (old > 0) {
            memcpy(next, node->buf.slots, old);
        }
        rt_buf_drop_storage(node);
        node->free_fn = NULL;
        node->free_ctx = NULL;
        if (!plain) {
            rt_current_free_hook(&node->free_fn, &node->free_ctx);
        }
    }
    node->buf.slots = next;
    node->bytes = bytes;
}

static void rt_buf_reserve_bytes(RtBuf *buf, int64_t capacity, size_t elem,
                                 bool zeroed) {
    uint64_t new_cap;
    if (buf == NULL || elem == 0) {
        rt_trap(RT_TRAP_R0000);
    }
    if (capacity < 0) {
        rt_trap(RT_TRAP_R0010);
    }
    new_cap = (uint64_t)capacity;
    if (new_cap <= buf->cap) {
        return;
    }
    if (new_cap > (uint64_t)(PTRDIFF_MAX / elem)) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_buf_grow((RtBufNode *)(void *)buf, (size_t)new_cap * elem, zeroed);
    buf->cap = new_cap;
}

void rt_buf_reserve(RtBuf *buf, int64_t capacity) {
    rt_buf_reserve_bytes(buf, capacity, RT_BUF_SLOT_SIZE, true);
}

void rt_buf_reserve_sized(RtBuf *buf, int64_t capacity, size_t elem_size) {
    rt_buf_reserve_bytes(buf, capacity, elem_size, false);
}

void rt_buf_free(RtBuf *buf) {
    RtBufNode *node = (RtBufNode *)(void *)buf;
    if (node == NULL) {
        return;
    }
    rt_buf_drop_storage(node);
    node->free_fn = NULL;
    node->free_ctx = NULL;
}

void rt_buf_release(RtBuf *buf) {
    RtBufNode *node = (RtBufNode *)(void *)buf;
    RtBufCache *cache = &rt_buf_cache;
    if (node == NULL || !node->live) {
        return;
    }
    rt_buf_free(buf);
    node->live = false;
    node->next = cache->head;
    cache->head = node;
    cache->count++;
    if (cache->count > RT_BUF_CACHE_MAX) {
        rt_buf_cache_spill(cache, RT_BUF_CACHE_MAX / 2u);
    } else if (!cache->registered) {
        cache->registered = true;
        if (rt_buf_key_ok) {
            (void)pthread_setspecific(rt_buf_key, cache);
        }
    }
}

void rt_buf_get(RtBuf *buf, int64_t index, void *dst, size_t size) {
    rt_buf_get_fast(buf, index, dst, size);
}

void rt_buf_set(RtBuf *buf, int64_t index, const void *src, size_t size) {
    rt_buf_set_fast(buf, index, src, size);
}

void *rt_ptr_add(const void *ptr, int64_t n, size_t elem_size) {
    uint64_t bytes;
    uintptr_t base;
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0014);
    }
    if (elem_size == 0) {
        rt_trap(RT_TRAP_R0000);
    }
    if (n > 0) {
        uint64_t un = (uint64_t)n;
        if (un > UINT64_MAX / (uint64_t)elem_size) {
            rt_trap(RT_TRAP_R0002);
        }
        bytes = un * (uint64_t)elem_size;
        base = (uintptr_t)ptr;
        if (bytes > (uint64_t)(UINTPTR_MAX - base)) {
            rt_trap(RT_TRAP_R0002);
        }
        return (void *)(base + (uintptr_t)bytes);
    }
    {
        uint64_t mag = (uint64_t)(-(n + 1)) + 1u;
        if (mag > UINT64_MAX / (uint64_t)elem_size) {
            rt_trap(RT_TRAP_R0002);
        }
        bytes = mag * (uint64_t)elem_size;
        base = (uintptr_t)ptr;
        if (bytes > (uint64_t)base) {
            rt_trap(RT_TRAP_R0002);
        }
        return (void *)(base - (uintptr_t)bytes);
    }
}

void *rt_slice_alloc(uint64_t count, size_t elem_size) {
    uint64_t bytes;
    void *p;
    if (count == 0) {
        return NULL;
    }
    if (elem_size == 0 || count > UINT64_MAX / (uint64_t)elem_size) {
        rt_trap(RT_TRAP_R0013);
    }
    bytes = count * (uint64_t)elem_size;
    if (bytes > (uint64_t)SIZE_MAX) {
        rt_trap(RT_TRAP_R0013);
    }
    p = rt_slab_alloc_zeroed((size_t)bytes);
    if (p == NULL) {
        rt_trap(RT_TRAP_R0013);
    }
    return p;
}

void rt_ptr_check(const void *ptr) {
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0014);
    }
}

void *rt_raw_alloc(int64_t bytes) {
    void *p;
    if (bytes < 0 || (uint64_t)bytes > (uint64_t)SIZE_MAX) {
        rt_trap_detail(RT_TRAP_R0013, "invalid raw allocation size");
    }
    p = rt_track_alloc_zeroed((size_t)bytes);
    if (p == NULL) {
        rt_trap_detail(RT_TRAP_R0013, "raw allocation failed");
    }
    return p;
}

void rt_raw_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    if (!rt_track_free(ptr)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid raw free");
    }
}

uint64_t rt_ptr_addr(const void *ptr) {
    return (uint64_t)(uintptr_t)ptr;
}

void *rt_ptr_from_addr(uint64_t addr) {
    if (addr == 0u) {
        return NULL;
    }
    if (addr > (uint64_t)UINTPTR_MAX) {
        rt_trap(RT_TRAP_R0014);
    }
    return (void *)(uintptr_t)addr;
}

int64_t rt_ptr_atomic_load(const void *ptr) {
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0014);
    }
    return __atomic_load_n((const int64_t *)ptr, __ATOMIC_SEQ_CST);
}

void rt_ptr_atomic_store(void *ptr, int64_t value) {
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0014);
    }
    __atomic_store_n((int64_t *)ptr, value, __ATOMIC_SEQ_CST);
}

int64_t rt_ptr_atomic_cas(void *ptr, int64_t expected, int64_t desired) {
    int64_t cur = expected;
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0014);
    }
    if (__atomic_compare_exchange_n((int64_t *)ptr, &cur, desired, false,
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return expected;
    }
    return cur;
}

int64_t rt_ptr_atomic_add(void *ptr, int64_t delta) {
    if (ptr == NULL) {
        rt_trap(RT_TRAP_R0014);
    }
    return __atomic_fetch_add((int64_t *)ptr, delta, __ATOMIC_SEQ_CST);
}

/* ------------------------------------------------------------------ */
/* Monotonic clock, runtime TLS slots, and timer helpers               */
/* ------------------------------------------------------------------ */

static pthread_once_t rt_clock_once = PTHREAD_ONCE_INIT;
static int64_t rt_clock_base_ns = 0;

static void rt_clock_init(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        rt_clock_base_ns = (int64_t)ts.tv_sec * INT64_C(1000000000) +
                           (int64_t)ts.tv_nsec;
    } else {
        rt_clock_base_ns = 0;
    }
}

static int64_t rt_clock_raw_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return rt_clock_base_ns;
    }
    return (int64_t)ts.tv_sec * INT64_C(1000000000) +
           (int64_t)ts.tv_nsec;
}

int64_t rt_clock_now_ms(void) {
    int64_t now_ns;
    pthread_once(&rt_clock_once, rt_clock_init);
    now_ns = rt_clock_raw_ns() - rt_clock_base_ns;
    if (now_ns < 0) {
        now_ns = 0;
    }
    return now_ns / INT64_C(1000000);
}

int64_t rt_timer_after(int64_t ms) {
    int64_t now = rt_clock_now_ms();
    if (ms <= 0) {
        return now;
    }
    if (now > INT64_MAX - ms) {
        return INT64_MAX;
    }
    return now + ms;
}

bool rt_timer_expired(int64_t deadline_ms) {
    return rt_clock_now_ms() >= deadline_ms;
}

int64_t rt_timer_remaining_ms(int64_t deadline_ms) {
    int64_t now = rt_clock_now_ms();
    if (deadline_ms <= now) {
        return 0;
    }
    return deadline_ms - now;
}

/* Runtime thread-local storage slots. Each thread lazily receives a copy of
 * the template on first rt_tls_get; per-thread blocks are released by the
 * pthread key destructor (or the process-exit handler for the main thread). */
typedef struct RtTlsSlot {
    bool used;
    size_t size;
    uint8_t *init;
} RtTlsSlot;

typedef struct RtTlsThread {
    uint8_t **blocks;
    size_t nblocks;
} RtTlsThread;

static pthread_mutex_t rt_tls_mu = PTHREAD_MUTEX_INITIALIZER;
static RtTlsSlot *rt_tls_slots = NULL;
static size_t rt_tls_nslots = 0;
static size_t rt_tls_cap = 0;
static pthread_key_t rt_tls_key;
static pthread_once_t rt_tls_once = PTHREAD_ONCE_INIT;
static AEGIR_RT_THREAD_LOCAL RtTlsThread *rt_tls_self = NULL;

static void rt_tls_thread_destroy(void *p) {
    RtTlsThread *t = (RtTlsThread *)p;
    size_t i;
    if (t == NULL) {
        return;
    }
    for (i = 0; i < t->nblocks; i++) {
        free(t->blocks[i]);
    }
    free(t->blocks);
    free(t);
    rt_tls_self = NULL;
}

static void rt_tls_atexit(void) {
    if (rt_tls_self != NULL) {
        rt_tls_thread_destroy(rt_tls_self);
    }
}

static void rt_tls_key_init(void) {
    if (pthread_key_create(&rt_tls_key, rt_tls_thread_destroy) == 0) {
        (void)atexit(rt_tls_atexit);
    }
}

uint64_t rt_tls_create(size_t size, const void *init) {
    RtTlsSlot *slot;
    size_t bytes = size == 0 ? 1u : size;
    uint8_t *copy;
    pthread_once(&rt_tls_once, rt_tls_key_init);
    copy = (uint8_t *)calloc(1u, bytes);
    if (copy == NULL) {
        rt_trap_detail(RT_TRAP_R0013, "thread-local template allocation failed");
    }
    if (init != NULL) {
        memcpy(copy, init, size);
    }
    (void)pthread_mutex_lock(&rt_tls_mu);
    if (rt_tls_nslots == rt_tls_cap) {
        size_t new_cap = rt_tls_cap == 0 ? 8u : rt_tls_cap * 2u;
        RtTlsSlot *grown;
        if (new_cap > SIZE_MAX / sizeof(RtTlsSlot)) {
            (void)pthread_mutex_unlock(&rt_tls_mu);
            free(copy);
            rt_trap_detail(RT_TRAP_R0013, "thread-local slot table overflow");
        }
        grown = (RtTlsSlot *)realloc(rt_tls_slots,
                                     new_cap * sizeof(RtTlsSlot));
        if (grown == NULL) {
            (void)pthread_mutex_unlock(&rt_tls_mu);
            free(copy);
            rt_trap_detail(RT_TRAP_R0013, "thread-local slot table failed");
        }
        memset(grown + rt_tls_cap, 0,
               (new_cap - rt_tls_cap) * sizeof(RtTlsSlot));
        rt_tls_slots = grown;
        rt_tls_cap = new_cap;
    }
    slot = &rt_tls_slots[rt_tls_nslots];
    slot->used = true;
    slot->size = size;
    slot->init = copy;
    rt_tls_nslots++;
    {
        uint64_t id = (uint64_t)rt_tls_nslots;
        (void)pthread_mutex_unlock(&rt_tls_mu);
        return id;
    }
}

void *rt_tls_get(uint64_t slot_id) {
    RtTlsSlot *slot;
    uint8_t *block;
    size_t idx;
    if (slot_id == 0u || slot_id > (uint64_t)rt_tls_nslots) {
        rt_trap_detail(RT_TRAP_R0000, "invalid thread-local slot");
    }
    idx = (size_t)(slot_id - 1u);
    pthread_once(&rt_tls_once, rt_tls_key_init);
    if (rt_tls_self == NULL) {
        rt_tls_self = (RtTlsThread *)calloc(1, sizeof(RtTlsThread));
        if (rt_tls_self == NULL) {
            rt_trap_detail(RT_TRAP_R0013, "thread-local state allocation failed");
        }
        (void)pthread_setspecific(rt_tls_key, rt_tls_self);
    }
    (void)pthread_mutex_lock(&rt_tls_mu);
    slot = &rt_tls_slots[idx];
    if (!slot->used) {
        (void)pthread_mutex_unlock(&rt_tls_mu);
        rt_trap_detail(RT_TRAP_R0000, "invalid thread-local slot");
    }
    if (rt_tls_self->nblocks <= idx) {
        size_t new_n = idx + 1u;
        uint8_t **grown = (uint8_t **)realloc(
            rt_tls_self->blocks, new_n * sizeof(uint8_t *));
        if (grown == NULL) {
            (void)pthread_mutex_unlock(&rt_tls_mu);
            rt_trap_detail(RT_TRAP_R0013, "thread-local block table failed");
        }
        memset(grown + rt_tls_self->nblocks, 0,
               (new_n - rt_tls_self->nblocks) * sizeof(uint8_t *));
        rt_tls_self->blocks = grown;
        rt_tls_self->nblocks = new_n;
    }
    if (rt_tls_self->blocks[idx] == NULL) {
        size_t bytes = slot->size == 0 ? 1u : slot->size;
        block = (uint8_t *)calloc(1u, bytes);
        if (block == NULL) {
            (void)pthread_mutex_unlock(&rt_tls_mu);
            rt_trap_detail(RT_TRAP_R0013,
                           "thread-local block allocation failed");
        }
        if (slot->init != NULL && slot->size > 0) {
            memcpy(block, slot->init, slot->size);
        }
        rt_tls_self->blocks[idx] = block;
    }
    block = rt_tls_self->blocks[idx];
    (void)pthread_mutex_unlock(&rt_tls_mu);
    return (void *)block;
}

void rt_tls_free(uint64_t slot_id) {
    size_t idx;
    if (slot_id == 0u || slot_id > (uint64_t)rt_tls_nslots) {
        rt_trap_detail(RT_TRAP_R0000, "invalid thread-local slot");
    }
    idx = (size_t)(slot_id - 1u);
    (void)pthread_mutex_lock(&rt_tls_mu);
    if (rt_tls_slots[idx].used) {
        rt_tls_slots[idx].used = false;
        free(rt_tls_slots[idx].init);
        rt_tls_slots[idx].init = NULL;
        rt_tls_slots[idx].size = 0;
    }
    (void)pthread_mutex_unlock(&rt_tls_mu);
}

int64_t rt_str_len(const uint8_t *ptr, uint32_t len) {
    return rt_str_len_fast(ptr, len);
}

int32_t rt_str_byte(const uint8_t *ptr, uint32_t len, int64_t index) {
    return rt_str_byte_fast(ptr, len, index);
}

void rt_str_slice(const uint8_t *ptr, uint32_t len, int64_t start,
                  int64_t count, const uint8_t **out_ptr,
                  uint32_t *out_len) {
    uint32_t real_len = len & RT_STR_LEN_MASK;
    bool owned = (len & RT_STR_OWNED_BIT) != 0u;
    if (start < 0 || count < 0 ||
        (uint64_t)start > (uint64_t)real_len ||
        (uint64_t)count > (uint64_t)real_len - (uint64_t)start) {
        rt_trap(RT_TRAP_R0011);
    }
    if (count == 0) {
        if (out_ptr != NULL) {
            *out_ptr = (const uint8_t *)"";
        }
        if (out_len != NULL) {
            *out_len = 0u;
        }
        return;
    }
    if (!owned) {
        if (out_ptr != NULL) {
            *out_ptr = (ptr == NULL) ? NULL : ptr + (size_t)start;
        }
        if (out_len != NULL) {
            *out_len = (uint32_t)count;
        }
        return;
    }
    if (start == 0 && (uint64_t)count == (uint64_t)real_len) {
        rt_str_retain_fast(ptr, len);
        if (out_ptr != NULL) {
            *out_ptr = ptr;
        }
        if (out_len != NULL) {
            *out_len = len;
        }
        return;
    }
    {
        uint8_t *buf = rt_str_alloc((size_t)count);
        memcpy(buf, ptr + (size_t)start, (size_t)count);
        if (out_ptr != NULL) {
            *out_ptr = buf;
        }
        if (out_len != NULL) {
            *out_len = (uint32_t)count | RT_STR_OWNED_BIT;
        }
    }
}

#define RT_FMT_CORE_CAP 512u

static bool rt_fmt_spec_check(uint64_t bits, FmtValueKind kind,
                              FormatSpec *sp) {
    if (!fmt_spec_valid_bits(bits)) {
        return false;
    }
    *sp = fmt_spec_unpack(bits);
    return fmt_spec_validate_kind(sp, kind, NULL, NULL);
}

static size_t rt_fmt_pad_text(const char *core, size_t core_len, bool numeric,
                              bool special, const FormatSpec *sp, char *buf,
                              size_t cap) {
    size_t width = sp->present ? (size_t)sp->width : 0u;
    size_t total = core_len > width ? core_len : width;
    size_t pad;
    size_t left;
    size_t right;
    size_t pos = 0;
    FmtAlign align;
    if (total > 65535u || total > cap) {
        return 0;
    }
    if (total <= core_len) {
        if (core_len > 0) {
            if (buf == NULL) {
                return 0;
            }
            memmove(buf, core, core_len);
        }
        return core_len;
    }
    if (buf == NULL) {
        return 0;
    }
    pad = total - core_len;
    if (numeric && sp->present && sp->zero && !special) {
        size_t lead = 0;
        if (core_len > 0 && (core[0] == '+' || core[0] == '-')) {
            buf[pos++] = core[0];
            lead = 1u;
        }
        memset(buf + pos, '0', pad);
        pos += pad;
        if (core_len > lead) {
            memcpy(buf + pos, core + lead, core_len - lead);
        }
        return total;
    }
    align = sp->present ? sp->align : FMT_ALIGN_DEFAULT;
    if (align == FMT_ALIGN_DEFAULT) {
        align = numeric ? FMT_ALIGN_RIGHT : FMT_ALIGN_LEFT;
    }
    if (align == FMT_ALIGN_LEFT) {
        left = 0;
        right = pad;
    } else if (align == FMT_ALIGN_CENTER) {
        left = pad / 2u;
        right = pad - left;
    } else {
        left = pad;
        right = 0;
    }
    if (left > 0) {
        memset(buf, ' ', left);
    }
    pos = left;
    if (core_len > 0) {
        memcpy(buf + pos, core, core_len);
    }
    pos += core_len;
    if (right > 0) {
        memset(buf + pos, ' ', right);
    }
    return total;
}

static size_t rt_fmt_int_core(uint64_t mag, bool neg, const FormatSpec *sp,
                              char *buf, size_t cap) {
    static const char lower[] = "0123456789abcdef";
    static const char upper[] = "0123456789ABCDEF";
    char digits[72];
    size_t nd = 0;
    unsigned base = 10u;
    const char *alphabet = lower;
    size_t pos = 0;
    char sign = 0;
    size_t k;
    FmtType type = sp->present ? sp->type : FMT_TYPE_NONE;
    if (type == FMT_TYPE_HEX) {
        base = 16u;
    } else if (type == FMT_TYPE_HEX_UP) {
        base = 16u;
        alphabet = upper;
    } else if (type == FMT_TYPE_OCT) {
        base = 8u;
    } else if (type == FMT_TYPE_BIN) {
        base = 2u;
    }
    do {
        digits[nd++] = alphabet[(size_t)(mag % (uint64_t)base)];
        mag /= (uint64_t)base;
    } while (mag != 0u);
    if (neg) {
        sign = '-';
    } else if (sp->present && sp->sign == FMT_SIGN_PLUS) {
        sign = '+';
    }
    if (sign != 0) {
        if (pos >= cap) {
            return 0;
        }
        buf[pos++] = sign;
    }
    if (nd > cap - pos) {
        return 0;
    }
    for (k = 0; k < nd; k++) {
        buf[pos + k] = digits[nd - 1u - k];
    }
    return pos + nd;
}

static size_t rt_fmt_float_core(double v, bool f32, const FormatSpec *sp,
                                bool *special, char *buf, size_t cap) {
    FmtType type = sp->present ? sp->type : FMT_TYPE_NONE;
    bool has_prec = sp->present && sp->has_precision;
    int prec = (int)sp->precision;
    bool neg;
    double mag;
    size_t pos = 0;
    int n;
    *special = false;
    if (isnan(v)) {
        if (cap < 3u) {
            return 0;
        }
        memcpy(buf, "nan", 3);
        *special = true;
        return 3u;
    }
    neg = signbit(v) != 0;
    mag = neg ? -v : v;
    if (isinf(v)) {
        if (neg) {
            if (pos >= cap) {
                return 0;
            }
            buf[pos++] = '-';
        } else if (sp->present && sp->sign == FMT_SIGN_PLUS) {
            if (pos >= cap) {
                return 0;
            }
            buf[pos++] = '+';
        }
        if (cap - pos < 3u) {
            return 0;
        }
        memcpy(buf + pos, "inf", 3);
        *special = true;
        return pos + 3u;
    }
    if (neg) {
        if (pos >= cap) {
            return 0;
        }
        buf[pos++] = '-';
    } else if (sp->present && sp->sign == FMT_SIGN_PLUS) {
        if (pos >= cap) {
            return 0;
        }
        buf[pos++] = '+';
    }
    if (pos >= cap) {
        return 0;
    }
    if (!sp->present || (type == FMT_TYPE_NONE && !has_prec)) {
        n = snprintf(buf + pos, cap - pos, f32 ? "%.9g" : "%.17g", mag);
    } else if (type == FMT_TYPE_NONE) {
        n = snprintf(buf + pos, cap - pos, "%.*g", prec, mag);
    } else if (type == FMT_TYPE_FIXED) {
        int p = has_prec ? prec : 6;
        n = snprintf(buf + pos, cap - pos, "%.*f", p, mag);
    } else if (type == FMT_TYPE_SCI) {
        int p = has_prec ? prec : 6;
        n = snprintf(buf + pos, cap - pos, "%.*e", p, mag);
    } else if (type == FMT_TYPE_SCI_UP) {
        int p = has_prec ? prec : 6;
        n = snprintf(buf + pos, cap - pos, "%.*E", p, mag);
    } else if (type == FMT_TYPE_GEN) {
        int p = has_prec ? prec : 6;
        n = snprintf(buf + pos, cap - pos, "%.*g", p, mag);
    } else if (type == FMT_TYPE_GEN_UP) {
        int p = has_prec ? prec : 6;
        n = snprintf(buf + pos, cap - pos, "%.*G", p, mag);
    } else {
        return 0;
    }
    if (n < 0 || (size_t)n >= cap - pos) {
        return 0;
    }
    return pos + (size_t)n;
}

static void rt_str_fmt_emit(const char *core, size_t core_len, bool numeric,
                            bool special, const FormatSpec *sp,
                            const uint8_t **out_ptr, uint32_t *out_len) {
    size_t width = sp->present ? (size_t)sp->width : 0u;
    size_t total = core_len > width ? core_len : width;
    uint8_t *buf;
    if (total > 65535u) {
        rt_trap(RT_TRAP_R0013);
    }
    if (total == 0) {
        if (out_ptr != NULL) {
            *out_ptr = (const uint8_t *)"";
        }
        if (out_len != NULL) {
            *out_len = 0;
        }
        return;
    }
    buf = rt_str_alloc(total);
    if (rt_fmt_pad_text(core, core_len, numeric, special, sp, (char *)buf,
                        total) != total) {
        rt_str_release_fast(buf, (uint32_t)total | RT_STR_OWNED_BIT);
        rt_trap(RT_TRAP_R0013);
    }
    if (out_ptr != NULL) {
        *out_ptr = buf;
    }
    if (out_len != NULL) {
        *out_len = (uint32_t)total | RT_STR_OWNED_BIT;
    }
}

size_t rt_format_spec_bool(bool v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[16];
    size_t n;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_BOOL, &sp)) {
        return 0;
    }
    n = rt_format_bool(v, core, sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, false, false, &sp, buf, cap);
}

size_t rt_format_spec_i32(int32_t v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    size_t n;
    bool neg = v < 0;
    uint64_t mag = neg ? (uint64_t)(-(int64_t)v) : (uint64_t)v;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_SIGNED, &sp)) {
        return 0;
    }
    n = rt_fmt_int_core(mag, neg, &sp, core, sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, true, false, &sp, buf, cap);
}

size_t rt_format_spec_i64(int64_t v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    size_t n;
    bool neg = v < 0;
    uint64_t mag = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_SIGNED, &sp)) {
        return 0;
    }
    n = rt_fmt_int_core(mag, neg, &sp, core, sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, true, false, &sp, buf, cap);
}

size_t rt_format_spec_u32(uint32_t v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    size_t n;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_UNSIGNED, &sp)) {
        return 0;
    }
    n = rt_fmt_int_core((uint64_t)v, false, &sp, core, sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, true, false, &sp, buf, cap);
}

size_t rt_format_spec_u64(uint64_t v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    size_t n;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_UNSIGNED, &sp)) {
        return 0;
    }
    n = rt_fmt_int_core(v, false, &sp, core, sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, true, false, &sp, buf, cap);
}

size_t rt_format_spec_f32(float v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    bool special = false;
    size_t n;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_FLOAT, &sp)) {
        return 0;
    }
    n = rt_fmt_float_core((double)v, true, &sp, &special, core,
                          sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, true, special, &sp, buf, cap);
}

size_t rt_format_spec_f64(double v, uint64_t spec, char *buf, size_t cap) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    bool special = false;
    size_t n;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_FLOAT, &sp)) {
        return 0;
    }
    n = rt_fmt_float_core(v, false, &sp, &special, core, sizeof(core));
    if (n == 0) {
        return 0;
    }
    return rt_fmt_pad_text(core, n, true, special, &sp, buf, cap);
}

size_t rt_format_spec_str(const uint8_t *data, uint32_t len, uint64_t spec,
                          char *buf, size_t cap) {
    uint32_t real_len = len & RT_STR_LEN_MASK;
    FormatSpec sp;
    size_t width;
    size_t total;
    size_t pad;
    size_t left;
    size_t right;
    FmtAlign align;
    if (buf == NULL || !rt_fmt_spec_check(spec, FMT_VAL_STR, &sp)) {
        return 0;
    }
    if (real_len > 0 && data == NULL) {
        return 0;
    }
    width = sp.present ? (size_t)sp.width : 0u;
    total = (size_t)real_len > width ? (size_t)real_len : width;
    if (total > 65535u || total > cap) {
        return 0;
    }
    if (total == 0u) {
        return 0;
    }
    if (total <= (size_t)real_len) {
        memmove(buf, data, (size_t)real_len);
        return (size_t)real_len;
    }
    pad = total - (size_t)len;
    align = sp.present ? sp.align : FMT_ALIGN_DEFAULT;
    if (align == FMT_ALIGN_DEFAULT) {
        align = FMT_ALIGN_LEFT;
    }
    if (align == FMT_ALIGN_RIGHT) {
        left = pad;
        right = 0;
    } else if (align == FMT_ALIGN_CENTER) {
        left = pad / 2u;
        right = pad - left;
    } else {
        left = 0;
        right = pad;
    }
    if (left > 0) {
        memset(buf, ' ', left);
    }
    if (len > 0) {
        memcpy(buf + left, data, (size_t)len);
    }
    if (right > 0) {
        memset(buf + left + (size_t)len, ' ', right);
    }
    return total;
}

void rt_str_fmt_bool(bool v, uint64_t spec, const uint8_t **out_ptr,
                     uint32_t *out_len) {
    FormatSpec sp;
    char core[16];
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_BOOL, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_format_bool(v, core, sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, false, false, &sp, out_ptr, out_len);
}

void rt_str_fmt_i32(int32_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    bool neg = v < 0;
    uint64_t mag = neg ? (uint64_t)(-(int64_t)v) : (uint64_t)v;
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_SIGNED, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_fmt_int_core(mag, neg, &sp, core, sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, true, false, &sp, out_ptr, out_len);
}

void rt_str_fmt_i64(int64_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    bool neg = v < 0;
    uint64_t mag = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_SIGNED, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_fmt_int_core(mag, neg, &sp, core, sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, true, false, &sp, out_ptr, out_len);
}

void rt_str_fmt_u32(uint32_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_UNSIGNED, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_fmt_int_core((uint64_t)v, false, &sp, core, sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, true, false, &sp, out_ptr, out_len);
}

void rt_str_fmt_u64(uint64_t v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_UNSIGNED, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_fmt_int_core(v, false, &sp, core, sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, true, false, &sp, out_ptr, out_len);
}

void rt_str_fmt_f32(float v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    bool special = false;
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_FLOAT, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_fmt_float_core((double)v, true, &sp, &special, core,
                          sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, true, special, &sp, out_ptr, out_len);
}

void rt_str_fmt_f64(double v, uint64_t spec, const uint8_t **out_ptr,
                    uint32_t *out_len) {
    FormatSpec sp;
    char core[RT_FMT_CORE_CAP];
    bool special = false;
    size_t n;
    if (!rt_fmt_spec_check(spec, FMT_VAL_FLOAT, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    n = rt_fmt_float_core(v, false, &sp, &special, core, sizeof(core));
    if (n == 0) {
        rt_trap(RT_TRAP_R0013);
    }
    rt_str_fmt_emit(core, n, true, special, &sp, out_ptr, out_len);
}

void rt_str_fmt_str(const uint8_t *data, uint32_t len, uint64_t spec,
                    const uint8_t **out_ptr, uint32_t *out_len) {
    uint32_t real_len = len & RT_STR_LEN_MASK;
    FormatSpec sp;
    size_t width;
    size_t total;
    uint8_t *buf;
    if (!rt_fmt_spec_check(spec, FMT_VAL_STR, &sp)) {
        rt_trap_detail(RT_TRAP_R0000, "invalid format specifier");
    }
    if (real_len > 0 && data == NULL) {
        rt_trap_detail(RT_TRAP_R0000, "null string data");
    }
    width = sp.present ? (size_t)sp.width : 0u;
    total = (size_t)real_len > width ? (size_t)real_len : width;
    if (total > 65535u) {
        rt_trap(RT_TRAP_R0013);
    }
    if (total == 0u) {
        if (out_ptr != NULL) {
            *out_ptr = (const uint8_t *)"";
        }
        if (out_len != NULL) {
            *out_len = 0;
        }
        return;
    }
    buf = rt_str_alloc(total);
    if (rt_format_spec_str(data, real_len, spec, (char *)buf, total) != total) {
        rt_str_release_fast(buf, (uint32_t)total | RT_STR_OWNED_BIT);
        rt_trap(RT_TRAP_R0013);
    }
    if (out_ptr != NULL) {
        *out_ptr = buf;
    }
    if (out_len != NULL) {
        *out_len = (uint32_t)total | RT_STR_OWNED_BIT;
    }
}

void rt_str_from_bool(bool v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_bool(v, 0, out_ptr, out_len);
}

void rt_str_from_i32(int32_t v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_i32(v, 0, out_ptr, out_len);
}

void rt_str_from_i64(int64_t v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_i64(v, 0, out_ptr, out_len);
}

void rt_str_from_u32(uint32_t v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_u32(v, 0, out_ptr, out_len);
}

void rt_str_from_u64(uint64_t v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_u64(v, 0, out_ptr, out_len);
}

void rt_str_from_f32(float v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_f32(v, 0, out_ptr, out_len);
}

void rt_str_from_f64(double v, const uint8_t **out_ptr, uint32_t *out_len) {
    rt_str_fmt_f64(v, 0, out_ptr, out_len);
}

void rt_str_concat(const uint8_t *a_ptr, uint32_t a_len,
                   const uint8_t *b_ptr, uint32_t b_len,
                   const uint8_t **out_ptr, uint32_t *out_len) {
    uint32_t al = a_len & RT_STR_LEN_MASK;
    uint32_t bl = b_len & RT_STR_LEN_MASK;
    uint64_t total = (uint64_t)al + (uint64_t)bl;
    uint8_t *buf;
    if (total > 65535u) {
        rt_trap(RT_TRAP_R0013);
    }
    if (total == 0) {
        if (out_ptr != NULL) {
            *out_ptr = (const uint8_t *)"";
        }
        if (out_len != NULL) {
            *out_len = 0;
        }
        return;
    }
    if (al == 0) {
        rt_str_retain_fast(b_ptr, b_len);
        if (out_ptr != NULL) {
            *out_ptr = b_ptr;
        }
        if (out_len != NULL) {
            *out_len = b_len;
        }
        return;
    }
    if (bl == 0) {
        rt_str_retain_fast(a_ptr, a_len);
        if (out_ptr != NULL) {
            *out_ptr = a_ptr;
        }
        if (out_len != NULL) {
            *out_len = a_len;
        }
        return;
    }
    buf = rt_str_alloc((size_t)total);
    memcpy(buf, a_ptr, al);
    memcpy(buf + al, b_ptr, bl);
    if (out_ptr != NULL) {
        *out_ptr = buf;
    }
    if (out_len != NULL) {
        *out_len = (uint32_t)total | RT_STR_OWNED_BIT;
    }
}

bool rt_str_eq(const uint8_t *a_ptr, uint32_t a_len,
               const uint8_t *b_ptr, uint32_t b_len) {
    uint32_t al = a_len & RT_STR_LEN_MASK;
    uint32_t bl = b_len & RT_STR_LEN_MASK;
    if (al != bl) {
        return false;
    }
    if (al == 0) {
        return true;
    }
    if (a_ptr == NULL || b_ptr == NULL) {
        return false;
    }
    return memcmp(a_ptr, b_ptr, al) == 0;
}

int32_t rt_str_cmp(const uint8_t *a_ptr, uint32_t a_len,
                   const uint8_t *b_ptr, uint32_t b_len) {
    uint32_t al = a_len & RT_STR_LEN_MASK;
    uint32_t bl = b_len & RT_STR_LEN_MASK;
    uint32_t n = al < bl ? al : bl;
    uint32_t i;
    for (i = 0; i < n; i++) {
        uint8_t ac = a_ptr != NULL ? a_ptr[i] : 0u;
        uint8_t bc = b_ptr != NULL ? b_ptr[i] : 0u;
        if (ac != bc) {
            return ac < bc ? -1 : 1;
        }
    }
    if (al < bl) {
        return -1;
    }
    if (al > bl) {
        return 1;
    }
    return 0;
}

void rt_assert(bool cond) {
    if (!cond) {
        rt_trap(RT_TRAP_R0012);
    }
}

/* ------------------------------------------------------------------ */
/* Program arguments and bounded file I/O                              */
/* ------------------------------------------------------------------ */

#define RT_FS_MAX_FILE 4194304u

static pthread_mutex_t rt_args_mu = PTHREAD_MUTEX_INITIALIZER;
static int rt_args_argc = 0;
static char **rt_args_argv = NULL;

void rt_set_program_args(int argc, char **argv) {
    (void)pthread_mutex_lock(&rt_args_mu);
    rt_args_argc = argc;
    rt_args_argv = argv;
    (void)pthread_mutex_unlock(&rt_args_mu);
}

int32_t rt_arg_count(void) {
    int32_t n;
    (void)pthread_mutex_lock(&rt_args_mu);
    n = rt_args_argc > 0 ? (int32_t)(rt_args_argc - 1) : 0;
    (void)pthread_mutex_unlock(&rt_args_mu);
    return n;
}

void rt_arg_at(int32_t index, const uint8_t **data, uint32_t *len) {
    const char *s = NULL;
    if (data != NULL) {
        *data = NULL;
    }
    if (len != NULL) {
        *len = 0;
    }
    if (index < 0) {
        return;
    }
    (void)pthread_mutex_lock(&rt_args_mu);
    if (rt_args_argv != NULL && index + 1 < rt_args_argc) {
        s = rt_args_argv[index + 1];
    }
    (void)pthread_mutex_unlock(&rt_args_mu);
    if (s == NULL) {
        return;
    }
    {
        size_t n = strlen(s);
        if (n > 65535u) {
            n = 65535u;
        }
        if (data != NULL) {
            *data = (const uint8_t *)s;
        }
        if (len != NULL) {
            *len = (uint32_t)n;
        }
    }
}

static bool rt_path_buf(const uint8_t *path, uint32_t path_len, char *dst,
                        size_t cap) {
    uint32_t real_len = path_len & RT_STR_LEN_MASK;
    if (path == NULL || (size_t)real_len + 1u > cap) {
        return false;
    }
    if (real_len > 0 && memchr(path, 0, real_len) != NULL) {
        return false;
    }
    memcpy(dst, path, (size_t)real_len);
    dst[real_len] = '\0';
    return true;
}

bool rt_fs_exists(const uint8_t *path, uint32_t path_len) {
    char buf[4096];
    struct stat sb;
    if (!rt_path_buf(path, path_len, buf, sizeof(buf))) {
        return false;
    }
    return stat(buf, &sb) == 0;
}

bool rt_fs_read_file(const uint8_t *path, uint32_t path_len,
                     const uint8_t **out_data, uint32_t *out_len) {
    char pbuf[4096];
    int fd;
    RtStrHeader *hdr = NULL;
    uint8_t *buf = NULL;
    size_t len = 0;
    size_t cap = 8192;
    if (out_data != NULL) {
        *out_data = (const uint8_t *)"";
    }
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (!rt_path_buf(path, path_len, pbuf, sizeof(pbuf))) {
        return false;
    }
    fd = open(pbuf, O_RDONLY);
    if (fd < 0) {
        return false;
    }
    hdr = (RtStrHeader *)rt_alloc(sizeof(RtStrHeader) + cap + 1u);
    if (hdr == NULL) {
        (void)close(fd);
        return false;
    }
    buf = (uint8_t *)(hdr + 1);
    for (;;) {
        ssize_t n;
        if (len == cap) {
            size_t ncap;
            RtStrHeader *nhdr;
            uint8_t *tmp;
            if (cap >= (size_t)RT_FS_MAX_FILE) {
                (void)close(fd);
                rt_free(hdr);
                return false;
            }
            ncap = cap * 2u;
            if (ncap > (size_t)RT_FS_MAX_FILE) {
                ncap = (size_t)RT_FS_MAX_FILE;
            }
            nhdr = (RtStrHeader *)rt_alloc(sizeof(RtStrHeader) + ncap + 1u);
            if (nhdr == NULL) {
                (void)close(fd);
                rt_free(hdr);
                return false;
            }
            tmp = (uint8_t *)(nhdr + 1);
            memcpy(tmp, buf, len);
            rt_free(hdr);
            hdr = nhdr;
            buf = tmp;
            cap = ncap;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            rt_free(hdr);
            return false;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
        if (len > (size_t)RT_FS_MAX_FILE) {
            (void)close(fd);
            rt_free(hdr);
            return false;
        }
    }
    (void)close(fd);
    if (len == 0) {
        rt_free(hdr);
        if (out_data != NULL) {
            *out_data = (const uint8_t *)"";
        }
        if (out_len != NULL) {
            *out_len = 0;
        }
        return true;
    }
    atomic_init(&hdr->rc, 1u);
    hdr->pad0 = 0u;
    hdr->pad1 = 0u;
    buf[len] = '\0';
    if (out_data != NULL) {
        *out_data = buf;
    }
    if (out_len != NULL) {
        *out_len = (uint32_t)len | RT_STR_OWNED_BIT;
    }
    return true;
}

bool rt_fs_write_file(const uint8_t *path, uint32_t path_len,
                      const uint8_t *data, uint32_t data_len) {
    uint32_t real_len = data_len & RT_STR_LEN_MASK;
    char pbuf[4096];
    int fd;
    size_t off = 0;
    if (!rt_path_buf(path, path_len, pbuf, sizeof(pbuf))) {
        return false;
    }
    if (real_len > 0 && data == NULL) {
        return false;
    }
    fd = open(pbuf, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        return false;
    }
    while (off < (size_t)real_len) {
        ssize_t n = write(fd, data + off, (size_t)real_len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            (void)close(fd);
            return false;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0) {
        return false;
    }
    return true;
}
