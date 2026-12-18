#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
typedef struct { uint32_t x; uint32_t y; } Point;
static void step(Point *p) {
    uint32_t nx = p->x + p->y;
    if (nx > 1000) nx = nx - 1000;
    p->y = p->x;
    p->x = nx;
}
int main(void) {
    volatile uint32_t opaque_limit = 20000000u;
    uint32_t limit = opaque_limit;
    Point p = {0, 1};
    uint32_t i = 0;
    while (i < limit) {
        step(&p);
        i += 1;
    }
    printf("%" PRIu32 "\n%" PRIu32 "\n", p.x, p.y);
    return 0;
}
