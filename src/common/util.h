#ifndef AEGIR_COMMON_UTIL_H
#define AEGIR_COMMON_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define AEGIR_PRINTF_FMT(fmt_idx, arg_idx) \
    __attribute__((format(printf, fmt_idx, arg_idx)))
#define AEGIR_NORETURN __attribute__((noreturn))
#define AEGIR_THREAD_LOCAL __thread
#define AEGIR_ALIGNOF(type) __alignof__(type)
#else
#define AEGIR_PRINTF_FMT(fmt_idx, arg_idx)
#define AEGIR_NORETURN _Noreturn
#define AEGIR_THREAD_LOCAL _Thread_local
#define AEGIR_ALIGNOF(type) _Alignof(type)
#endif

/* Checked size arithmetic. */
static inline bool util_add_overflow(size_t a, size_t b, size_t *out) {
    if (a > SIZE_MAX - b) {
        return true;
    }
    *out = a + b;
    return false;
}

static inline bool util_mul_overflow(size_t a, size_t b, size_t *out) {
    if (a != 0 && b > SIZE_MAX / a) {
        return true;
    }
    *out = a * b;
    return false;
}

/* Fatal-on-failure allocation helpers for compiler-side host memory.
 * A failure prints the E0000 internal error line and exits(1).  These never
 * return NULL. */
void *xmalloc_or_fatal(size_t size);
void *xcalloc_or_fatal(size_t count, size_t size);
void *xrealloc_or_fatal(void *ptr, size_t size);

#endif
