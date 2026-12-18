#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint64_t value;
} Box;

static uint64_t combine(Box b, uint64_t acc) {
    return acc * 3u + b.value;
}

int main(void) {
    volatile uint64_t opaque_n = 5000000u;
    uint64_t n = opaque_n;
    uint64_t acc = 0;
    for (uint64_t i = 0; i < n; i++) {
        Box b;
        b.value = i;
        acc = combine(b, acc);
    }
    printf("%llu\n", (unsigned long long)acc);
    return 0;
}
