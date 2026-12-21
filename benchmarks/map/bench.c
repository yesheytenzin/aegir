#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { int64_t *keys; int64_t *vals; int64_t len; int64_t cap; } Map;
static void map_grow(Map *m) {
    int64_t next = m->cap * 2; if (next < 4) next = 4;
    m->keys = (int64_t *)realloc(m->keys, (size_t)next * sizeof(int64_t));
    m->vals = (int64_t *)realloc(m->vals, (size_t)next * sizeof(int64_t));
    m->cap = next;
}
static int map_insert(Map *m, int64_t key, int64_t value) {
    for (int64_t i = 0; i < m->len; i++) {
        if (m->keys[i] == key) { m->vals[i] = value; return 0; }
    }
    if (m->len == m->cap) map_grow(m);
    m->keys[m->len] = key; m->vals[m->len] = value; m->len += 1; return 1;
}
static int map_get(const Map *m, int64_t key, int64_t *out) {
    for (int64_t i = 0; i < m->len; i++) {
        if (m->keys[i] == key) { *out = m->vals[i]; return 1; }
    }
    *out = 0; return 0;
}
int main(void) {
    volatile uint64_t opaque_n = 80000;
    uint64_t n = opaque_n;
    Map m = { NULL, NULL, 0, 0 };
    for (uint64_t i = 0; i < 16; i++) map_insert(&m, (int64_t)i, (int64_t)(i * i));
    uint64_t acc = 0;
    for (uint64_t r = 0; r < n; r++) {
        int64_t key = (int64_t)(r & 15);
        int64_t got = 0;
        (void)map_get(&m, key, &got);
        uint64_t v = (uint64_t)got;
        uint64_t mix = v * UINT64_C(2654435761) + (r & 255);
        for (uint64_t k = 0; k < 256; k++) {
            mix = mix * 131 + (uint64_t)key + k;
            mix ^= mix >> 7;
        }
        acc += mix;
        if (map_insert(&m, key, (int64_t)(r & 255))) acc += 1000000;
    }
    printf("%llu\n", (unsigned long long)acc);
    printf("%lld\n", (long long)m.len);
    free(m.keys); free(m.vals);
    return 0;
}
