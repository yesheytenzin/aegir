#include <stdint.h>

struct Pair {
    int32_t a;
    int32_t b;
};

int32_t pair_sum(struct Pair p) {
    return p.a + p.b;
}
