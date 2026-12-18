#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
static uint32_t fib(uint32_t n) {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}
int main(void) {
    volatile uint32_t opaque_n = 36u;
    uint32_t n = opaque_n;
    printf("%" PRIu32 "\n", fib(n));
    return 0;
}
