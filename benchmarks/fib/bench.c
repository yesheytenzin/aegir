#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
static uint32_t fib(uint32_t n) {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}
int main(void) {
    printf("%" PRIu32 "\n", fib(28));
    return 0;
}
