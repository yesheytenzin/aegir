#include <stdint.h>
#include "export_tour.h"

Point add_point(Point a, Point b);

int32_t c_bridge(int32_t v) {
    Point p = add_point((Point){ v, 1 }, (Point){ 2, 3 });
    return p.x + p.y;
}
