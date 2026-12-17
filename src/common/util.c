#include "common/util.h"

#include <stdlib.h>

#include "common/diag.h"

void *xmalloc_or_fatal(size_t size) {
    void *p;
    if (size == 0) {
        size = 1;
    }
    p = malloc(size);
    if (p == NULL) {
        internal_error_fatal("out of memory");
    }
    return p;
}

void *xcalloc_or_fatal(size_t count, size_t size) {
    void *p;
    size_t total = 0;
    if (util_mul_overflow(count, size, &total)) {
        internal_error_fatal("allocation size overflow");
    }
    if (total == 0) {
        total = 1;
    }
    p = calloc(1, total);
    if (p == NULL) {
        internal_error_fatal("out of memory");
    }
    return p;
}

void *xrealloc_or_fatal(void *ptr, size_t size) {
    void *p;
    if (size == 0) {
        size = 1;
    }
    p = realloc(ptr, size);
    if (p == NULL) {
        internal_error_fatal("out of memory");
    }
    return p;
}
