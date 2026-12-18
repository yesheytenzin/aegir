#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
typedef struct { _Atomic int64_t *a; int32_t n; } Work;
static void *bump(void *arg) {
    Work *w = (Work *)arg;
    int32_t i = 0;
    while (i < w->n) {
        atomic_fetch_add_explicit(w->a, 1, memory_order_seq_cst);
        i += 1;
    }
    return NULL;
}
int main(void) {
    volatile int32_t opaque_n = 500000;
    int32_t n = opaque_n;
    _Atomic int64_t a = 0;
    pthread_t ts[4];
    Work ws[4];
    for (int k = 0; k < 4; k++) {
        ws[k].a = &a;
        ws[k].n = n;
        pthread_create(&ts[k], NULL, bump, &ws[k]);
    }
    for (int k = 0; k < 4; k++) pthread_join(ts[k], NULL);
    printf("%" PRId64 "\n", (int64_t)atomic_load_explicit(&a, memory_order_seq_cst));
    return 0;
}
