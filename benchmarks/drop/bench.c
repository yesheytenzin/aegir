#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    int64_t id;
} Res;

static _Atomic int64_t drop_sum = 0;

static void destroy(Res r) {
    int64_t current = atomic_load_explicit(&drop_sum, memory_order_seq_cst);
    atomic_store_explicit(&drop_sum, current + r.id, memory_order_seq_cst);
}

static inline int64_t consume(Res r) {
    int64_t value = r.id * 3 + 1;
    destroy(r);
    return value;
}

int main(void) {
    volatile int64_t opaque_n = 1500000;
    int64_t n = opaque_n;
    int64_t total = 0;
    int64_t i = 0;
    while (i < n) {
        Res r = { i };
        total += consume(r);
        i += 1;
    }
    printf("%lld\n", (long long)total);
    printf("%lld\n", (long long)atomic_load_explicit(&drop_sum, memory_order_seq_cst));
    return 0;
}
