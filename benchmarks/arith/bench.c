#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
int main(void) {
    uint64_t sum = 0;
    uint32_t i = 0;
    uint32_t n = 5000000;
    while (i < n) {
        sum = sum + (uint64_t)i;
        i = i + 1;
    }
    printf("%" PRIu64 "\n", sum);
    return 0;
}
