#include <pthread.h>
#include <stdint.h>

#include "callback_tour.h"

int32_t c_apply(int32_t (*cb)(int32_t), int32_t x) {
    if (cb == NULL) {
        return -1;
    }
    return cb(x);
}

int32_t c_apply_ud(int32_t (*cb)(int32_t *, int32_t), int32_t *ud, int32_t x) {
    if (cb == NULL) {
        return -2;
    }
    return cb(ud, x);
}

int32_t c_twice(int32_t (*cb)(int32_t), int32_t x) {
    if (cb == NULL) {
        return -3;
    }
    return cb(cb(x));
}

typedef struct ThreadCall {
    int32_t (*cb)(int32_t);
    int32_t x;
    int32_t result;
} ThreadCall;

static void *thread_call_main(void *arg) {
    ThreadCall *tc = (ThreadCall *)arg;
    tc->result = tc->cb(tc->x);
    return NULL;
}

int32_t c_run_on_thread(int32_t (*cb)(int32_t), int32_t x) {
    pthread_t t;
    ThreadCall tc;
    tc.cb = cb;
    tc.x = x;
    tc.result = -4;
    if (cb == NULL || pthread_create(&t, NULL, thread_call_main, &tc) != 0) {
        return -4;
    }
    (void)pthread_join(t, NULL);
    return tc.result;
}

static void *thread_export_main(void *arg) {
    int32_t *out = (int32_t *)arg;
    *out = aegir_cb_mul(*out);
    return NULL;
}

int32_t c_run_export_on_thread(int32_t x) {
    pthread_t t;
    int32_t out = x;
    if (pthread_create(&t, NULL, thread_export_main, &out) != 0) {
        return -5;
    }
    (void)pthread_join(t, NULL);
    return out;
}

int32_t c_call_export_cb(int32_t (*cb)(int32_t), int32_t x) {
    return aegir_apply_cb(cb, x);
}

int32_t c_call_export_direct(int32_t x) {
    return aegir_cb_mul(x);
}

int32_t c_call_export_ud(int32_t *ud, int32_t x) {
    return aegir_cb_ud(ud, x);
}
