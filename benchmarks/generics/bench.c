#include <stdint.h>
#include <stdio.h>

typedef struct {
    int64_t value;
} Box;

static int64_t bump(Box b, int64_t addend) {
    return b.value + addend;
}

int main(void) {
    int64_t acc = 0;
    for (int64_t i = 0; i < 20000; i++) {
        Box b;
        b.value = i;
        acc += bump(b, 1);
    }
    printf("%lld\n", (long long)acc);
    return 0;
}
