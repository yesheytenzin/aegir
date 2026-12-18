#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
int main(void) {
    volatile int64_t opaque_n = 4500000;
    int64_t n = opaque_n;
    const int64_t mod = 1000000007;
    int64_t h = 0;
    int64_t i = 0;
    while (i < n) {
        h = (h * 131 + i) % mod;
        i = i + 1;
    }
    printf("%" PRId64 "\n", h);
    return 0;
}
