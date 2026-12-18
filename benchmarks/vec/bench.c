#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    volatile size_t opaque_n = 8000000;
    size_t n = opaque_n;
    int64_t *v = (int64_t *)malloc(n * sizeof(int64_t));
    size_t len = 0;
    size_t cap = n;
    for (int64_t i = 0; (size_t)i < n; i++) {
        if (len == cap) {
            cap *= 2;
            v = (int64_t *)realloc(v, cap * sizeof(int64_t));
        }
        v[len++] = i;
    }
    int64_t sum = 0;
    for (size_t j = 0; j < len; j++) {
        sum += v[j];
    }
    printf("%lld\n", (long long)sum);
    free(v);
    return 0;
}
