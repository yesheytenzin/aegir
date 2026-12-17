#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
typedef struct { int32_t x; int32_t y; } Point;
static void step(Point *p) {
    p->x = p->x + 1;
    p->y = p->y + 2;
}
int main(void) {
    Point p = {0, 0};
    int32_t i = 0;
    while (i < 2000000) {
        step(&p);
        i = i + 1;
    }
    printf("%" PRId32 "\n%" PRId32 "\n", p.x, p.y);
    return 0;
}
