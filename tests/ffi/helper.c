#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct FfiPoint {
    int32_t x;
    int32_t y;
} FfiPoint;

_Static_assert(sizeof(FfiPoint) == 8, "FfiPoint layout");
_Static_assert(offsetof(FfiPoint, y) == 4, "FfiPoint field offset");

int32_t ffi_add(int32_t a, int32_t b) {
    return a + b;
}

int64_t ffi_mul64(int64_t a, int64_t b) {
    return a * b;
}

bool ffi_not(bool b) {
    return !b;
}

FfiPoint ffi_shift(FfiPoint p) {
    FfiPoint out;
    out.x = p.x + 1;
    out.y = p.y + 2;
    return out;
}
