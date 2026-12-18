#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
int main(void) {
    volatile uint32_t opaque_n = 100000000u;
    uint32_t n = opaque_n;
    uint64_t sum = 0;
    uint32_t i = 0;
    while (i < n) {
        sum = sum * 3 + (uint64_t)i;
        i = i + 1;
    }
    printf("%" PRIu64 "\n", sum);
    return 0;
}
